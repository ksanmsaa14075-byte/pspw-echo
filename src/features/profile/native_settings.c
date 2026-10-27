// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// local_native_settings=1: ReSkate Extension/Settings/local_native_settings.cpp. The profile settings manager keeps
// three option groups: LocalPerDevice (0) is saved by the game itself, the two cloud groups (1, 2) only by the backend.
// The setter hook saves every accepted change of a cloud option; the getter hook puts the saved value back the first
// time the game reads an option that differs. bool, int32 and float options; CString options are not saved yet.
// notes/re/profile_native_settings.md

#if defined(ADDR_PROFILE_SETTINGS_OWNER)
typedef struct {
    uint64_t type, data;
} NativeValue;
typedef const NativeValue *(*native_get_fn)(uint64_t group, const char *key);
typedef uint8_t (*native_set_fn)(uint64_t group, const char *key, uint64_t type, const NativeValue *value);
static Detour g_get_detour, g_set_detour;
static volatile int g_get_installed, g_set_installed;
#define native_get ((native_get_fn)g_get_detour.StubPtr)
#define native_set ((native_set_fn)g_set_detour.StubPtr)

// Asked on every option read the game makes: plain reads of the image global and the live manager, no system call.
static int cloud_location(uint64_t group) {
    uint64_t owner = *(const volatile uint64_t *)(g_base + ADDR_PROFILE_SETTINGS_OWNER);
    uint64_t manager = owner ? *(const volatile uint64_t *)(owner + ADDR_PROFILE_SETTINGS_MANAGER) : 0;
    if (!group || !manager)
        return 0;
    const volatile uint64_t *groups = *(const volatile uint64_t *const *)manager;
    uint64_t end = *(const volatile uint64_t *)(manager + 8);
    if (!groups || end - (uint64_t)groups != 3 * 8)
        return 0;
    return groups[1] == group ? 1 : groups[2] == group ? 2 : 0;
}

// Kind (save_db: 1 bool, 2 integer, 3 real) and value of a boxed option, 0 for any other type.
static int native_value(const NativeValue *v, double *value) {
    if (!v || !readable((uint64_t)v, sizeof(*v), NULL, NULL) || !v->data || !readable(v->data, 4, NULL, NULL))
        return 0;
    uint64_t type = v->type - g_base;
    if (type == ADDR_BOOL_TYPE) {
        uint8_t b = *(const volatile uint8_t *)v->data;
        *value = b;
        return b <= 1 ? 1 : 0;
    }
    if (type == ADDR_INT32_TYPE) {
        *value = *(const volatile int32_t *)v->data;
        return 2;
    }
    if (type == ADDR_FLOAT_TYPE) {
        *value = *(const volatile float *)v->data;
        return 3;
    }
    return 0;
}

static int restore(uint64_t group, const char *key, uint64_t type, int kind, const SaveDbNativeOption *saved) {
    union {
        uint8_t b;
        int32_t i;
        float f;
    } data;
    if (kind == 1 && saved->kind == 1)
        data.b = saved->value != 0;
    else if (kind == 2 && saved->kind == 2)
        data.i = (int32_t)saved->value;
    else if (kind == 3 && saved->kind != 1)
        data.f = (float)saved->value;
    else
        return 0;
    NativeValue boxed = {type, (uint64_t)&data}; // the setter clones the boxed value
    return native_set(group, key, type, &boxed);
}

// "Low camera" (ReSkate's camera height option, first_person_cycle.h): the game's UseHighCam profile option (true = the high camera, R3 flips
// it) is kept false, so the camera stays low behind the board. Done on the game's own read, like the restore below.
static int is_high_cam(const char *key) {
    static const char name[] = "UseHighCam";
    for (size_t i = 0; i < sizeof(name); i++)
        if (key[i] != name[i])
            return 0;
    return 1;
}

static const NativeValue *native_get_hook(uint64_t group, const char *key) {
    const NativeValue *result = native_get(group, key);
    double high;
    if (key && cfg_enabled("low_camera") && g_set_installed && is_high_cam(key) && native_value(result, &high) == 1 && high != 0) {
        SaveDbNativeOption low = {.kind = 1, .value = 0};
        static volatile uint32_t logged;
        if (restore(group, key, result->type, 1, &low) && __sync_fetch_and_add(&logged, 1) < 5)
            rs_log("OrbiSkate: [+%lu ms] native settings: UseHighCam forced low (group %lu)", elapsed_ms(), (unsigned long)group);
        return native_get(group, key);
    }
    int location = cloud_location(group);
    SaveDbNativeOption saved;
    double current;
    int kind;
    if (!location || !g_set_installed || save_db_native_option(location, key, &saved) != 1 || !(kind = native_value(result, &current)) ||
        current == saved.value)
        return result;
    if (!restore(group, key, result->type, kind, &saved))
        return result;
    static volatile uint32_t logged;
    if (__sync_fetch_and_add(&logged, 1) < 40)
        rs_log("OrbiSkate: [+%lu ms] native settings: '%s' (location %d) restored", elapsed_ms(), saved.key, location);
    return native_get(group, key); // the box may have been replaced
}

static uint8_t native_set_hook(uint64_t group, const char *key, uint64_t type, const NativeValue *value) {
    uint8_t changed = native_set(group, key, type, value);
    int location = changed && cfg_enabled("save_db") ? cloud_location(group) : 0;
    SaveDbNativeOption o;
    memset(&o, 0, sizeof(o));
    if (!location || !(o.kind = native_value(native_get(group, key), &o.value))) // read back the accepted value
        return changed;
    o.location = location;
    read_cstr((uint64_t)key, o.key, sizeof(o.key));
    int kept = save_db_record_native_option(&o);
    static volatile uint32_t logged;
    if (__sync_fetch_and_add(&logged, 1) < 40)
        rs_log("OrbiSkate: [+%lu ms] native settings: '%s' (location %d) %s", elapsed_ms(), o.key, location,
               kept ? "saved" : "not saved");
    return changed;
}

void hook_native_settings(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0x38 / 0x48 (17 bytes each)
    static const uint8_t get_displaced[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                              0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x38};
    static const uint8_t set_displaced[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                              0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x48};
    install_logging_hook("local_native_settings", "native_setting_get", &g_get_detour, (void *)native_get_hook,
                         get_displaced, sizeof(get_displaced), &g_get_installed);
    if (!g_get_installed)
        return; // the setter hook reads the accepted value back through the getter's stub
    install_logging_hook("local_native_settings", "native_setting_set", &g_set_detour, (void *)native_set_hook,
                         set_displaced, sizeof(set_displaced), &g_set_installed);
}
#else
void hook_native_settings(void) { rs_log("OrbiSkate: local_native_settings: no address for this game version"); }
#endif
