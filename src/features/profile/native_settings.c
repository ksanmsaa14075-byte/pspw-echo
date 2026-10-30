// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// local_native_settings=1: ReSkate Extension/Settings/local_native_settings.cpp. The profile settings manager keeps
// three option groups: LocalPerDevice (0), saved by the game itself on PC, and the two cloud groups (1, 2) only by the backend.
// The setter hook saves every accepted change of a cloud option; the getter hook puts the saved value back the first
// time the game reads an option that differs. On PS4 the camera options of group 0 were lost too (console 2026-10-29), so
// group 0 is saved as well, but only a player's edit (gameplay_user_edit): the game writes its defaults there at each load.
// bool, int32 and float options; CString options are not saved yet.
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
// Index of the group (0 LocalPerDevice, 1 and 2 cloud), -1 if unknown.
static int group_location(uint64_t group) {
    uint64_t owner = *(const volatile uint64_t *)(g_base + ADDR_PROFILE_SETTINGS_OWNER);
    uint64_t manager = owner ? *(const volatile uint64_t *)(owner + ADDR_PROFILE_SETTINGS_MANAGER) : 0;
    if (!group || !manager)
        return -1;
    const volatile uint64_t *groups = *(const volatile uint64_t *const *)manager;
    uint64_t end = *(const volatile uint64_t *)(manager + 8);
    if (!groups || end - (uint64_t)groups != 3 * 8)
        return -1;
    return groups[0] == group ? 0 : groups[1] == group ? 1 : groups[2] == group ? 2 : -1;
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

// "Low camera": the game's camera height button writes UseHighCam (true = the high camera) as the opposite of the height it
// reads; ReSkate (local_native_settings.cpp replace_camera_height) keeps another height by replacing that write. The game does
// not read the option back through the getter after a write (no read seen in the console log), so only the write is replaced.
// The low view itself is the plugin's (features/skater/low_camera.c); this keeps the game's camera low when it has the view.
static int is_high_cam(const char *key) {
    static const char name[] = "UseHighCam";
    for (size_t i = 0; i < sizeof(name); i++)
        if (key[i] != name[i])
            return 0;
    return 1;
}

static const NativeValue *native_get_hook(uint64_t group, const char *key) {
    const NativeValue *result = native_get(group, key);
    int location = group_location(group);
    // Diagnostic (replay editor's Advanced Edit shows no camera or effect options): the Replay* options the game reads, and
    // every key the group does not hold.
    static volatile uint32_t replay_logged;
    int missing = result == (const NativeValue *)(group + ADDR_PROFILE_SETTINGS_GROUP_EMPTY_BOX);
    if (key && (missing || (key[0] == 'R' && key[1] == 'e' && key[2] == 'p' && key[3] == 'l' && key[4] == 'a' && key[5] == 'y')) &&
        __sync_fetch_and_add(&replay_logged, 1) < 120) {
        char name[48] = "?";
        double value = 0;
        int kind = native_value(result, &value);
        read_cstr((uint64_t)key, name, sizeof(name));
        rs_log("OrbiSkate: [+%lu ms] native settings: read '%s' location %d %s kind %d value %g", elapsed_ms(), name, location,
               missing ? "MISSING" : "held", kind, value);
    }
    SaveDbNativeOption saved;
    double current;
    int kind;
    if (location < 0 || !g_set_installed || save_db_native_option(location, key, &saved) != 1 || !(kind = native_value(result, &current)) ||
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
    uint8_t low = 0;
    const NativeValue low_box = {type, (uint64_t)&low}; // the setter clones the boxed value
    double high;
    if (key && cfg_enabled("low_camera") && is_high_cam(key) && native_value(value, &high) == 1 && high != 0) {
        value = &low_box;
        static volatile uint32_t low_logged;
        if (__sync_fetch_and_add(&low_logged, 1) < 5)
            rs_log("OrbiSkate: [+%lu ms] native settings: UseHighCam write kept low", elapsed_ms());
    }
    uint8_t changed = native_set(group, key, type, value);
    int location = cfg_enabled("save_db") ? group_location(group) : -1;
    if ((location > 0 && !changed) || (location == 0 && !gameplay_user_edit()))
        location = -1;
    SaveDbNativeOption o;
    memset(&o, 0, sizeof(o));
    if (location < 0 || !(o.kind = native_value(native_get(group, key), &o.value))) { // read back the accepted value
        // Diagnostic (stance / button swap not kept across areas): every write the game makes that is not saved.
        static volatile uint32_t other_logged;
        char name[48] = "?";
        if (key)
            read_cstr((uint64_t)key, name, sizeof(name));
        // Why the setter refused (0x207b88b): key not in the group, or held under another type; else the value was the same.
        const NativeValue *held = native_get(group, key);
        const char *why = changed ? "" : held == (const NativeValue *)(group + ADDR_PROFILE_SETTINGS_GROUP_EMPTY_BOX) ? " (MISSING)"
                                       : held && readable((uint64_t)held, sizeof(*held), NULL, NULL) && held->type != type ? " (type)"
                                                                                                                           : " (same)";
        if (__sync_fetch_and_add(&other_logged, 1) < 200)
            rs_log("OrbiSkate: [+%lu ms] native settings: write '%s' group 0x%lx location %d changed %d%s not saved", elapsed_ms(),
                   name, (unsigned long)group, location, (int)changed, why);
        return changed;
    }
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
