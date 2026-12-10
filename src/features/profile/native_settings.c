// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/overlay/overlay.h"
#include "features/plugins/plugins.h"
#include "features/skater/first_person.h"
#include "features/skater/freecam.h"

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

// The replay editor's keyframe options (FOVKeyframeSetting, Tilt, Roll, X/YOffsetKeyframe...) live in the profile group but are
// per-edit state: saving them made the getter "restore" the old value on every read, so a FOV change snapped back at once.
static int is_replay_keyframe(const char *key) {
    char name[48] = "";
    if (!key)
        return 0;
    read_cstr((uint64_t)key, name, sizeof(name));
    for (const char *p = name; *p; p++)
        if (p[0] == 'K' && p[1] == 'e' && p[2] == 'y' && p[3] == 'f' && p[4] == 'r' && p[5] == 'a' && p[6] == 'm' && p[7] == 'e')
            return 1;
    return 0;
}

static const NativeValue *native_get_hook(uint64_t group, const char *key) {
    const NativeValue *result = native_get(group, key);
    int location = group_location(group);
    SaveDbNativeOption saved;
    double current;
    int kind;
    if (location < 0 || !g_set_installed || save_db_native_option(location, key, &saved) != 1 || !(kind = native_value(result, &current)) ||
        current == saved.value || is_replay_keyframe(key))
        return result;
    if (!restore(group, key, result->type, kind, &saved))
        return result;
    static volatile uint32_t logged;
    if (__sync_fetch_and_add(&logged, 1) < 40)
        rs_log("OrbiSkate: [+%lu ms] native settings: '%s' (location %d) restored", elapsed_ms(), saved.key, location);
    return native_get(group, key); // the box may have been replaced
}

// "First person in the camera cycle" (ReSkate Engine/Game/Skater/first_person_cycle.h cycle_height_write):
// R3 on the board goes high -> low -> first person -> a plugin's camera (reskate.camera.cycle) -> high; without first person in
// it (or where it cannot start), high -> low -> the plugin's camera -> high. The step into first person or the plugin's camera
// keeps the low camera behind it; the step out of the last one always lands on the high camera. The press of the menu combo
// also writes UseHighCam (39 ms after `menu OPEN`, skater_low_camera.md): a write within 300 ms of a menu open or close, or
// with the menu open, is left to the game. Returns 1 when it chose the height.
static int first_person_cycle(int game_high, uint8_t *out_high) {
    const uint64_t toggled = overlay_menu_toggled_ms();
    if (overlay_menu_open() || (toggled && elapsed_ms() < toggled + 300))
        return 0;
    const int enabled = cfg_enabled("first_person_cycle"), plugin = rs_plugin_camera_cycle(); // plugin: 0 out, 1 can enter, 2 on
    // Off the board, R3 re-enters first person only when "Third person on foot" (board_only) is off; the single
    // native cycle path handles R3 on and off the board (ReSkate first_person_cycle.h has no on-foot handler).
    const int can_enter = enabled && cfg_enabled("first_person") && !rs_freecam_active() &&
                          !(rs_first_person_on_foot() && rs_first_person_settings()->board_only);
    int first_person = 0, plugin_step = 0; // +1 enter, -1 leave
    if (plugin == 2)
        *out_high = 1, plugin_step = -1;
    else if (enabled && rs_first_person())
        *out_high = plugin != 1, first_person = -1, plugin_step = plugin == 1;
    else if (game_high && can_enter)
        *out_high = 0, first_person = 1;
    else if (game_high && plugin == 1)
        *out_high = 0, plugin_step = 1;
    else
        return 0;
    if (first_person)
        rs_first_person_set(first_person > 0);
    if (plugin_step)
        rs_plugin_camera_cycle_step(plugin_step > 0);
    rs_log("OrbiSkate: [+%lu ms] camera cycle: game wrote %s, first person %s, plugin camera %s, %s camera", elapsed_ms(),
           game_high ? "high" : "low", first_person > 0 ? "on" : first_person < 0 ? "off" : "kept",
           plugin_step > 0 ? "enter" : plugin_step < 0 ? "leave" : "kept", *out_high ? "high" : "low");
    return 1;
}

static uint8_t native_set_hook(uint64_t group, const char *key, uint64_t type, const NativeValue *value) {
    uint8_t low = 0, cycled = 0;
    const NativeValue low_box = {type, (uint64_t)&low}; // the setter clones the boxed value
    const NativeValue cycle_box = {type, (uint64_t)&cycled};
    double high;
    if (key && is_high_cam(key) && native_value(value, &high) == 1 && first_person_cycle(high != 0, &cycled)) {
        value = &cycle_box;
    } else if (key && cfg_enabled("low_camera") && is_high_cam(key) && native_value(value, &high) == 1 && high != 0) {
        value = &low_box;
        static volatile uint32_t low_logged;
        if (__sync_fetch_and_add(&low_logged, 1) < 5)
            rs_log("OrbiSkate: [+%lu ms] native settings: UseHighCam write kept low", elapsed_ms());
    }
    uint8_t changed = native_set(group, key, type, value);
    int location = cfg_enabled("save_db") ? group_location(group) : -1;
    if ((location > 0 && !changed) || (location == 0 && !gameplay_user_edit()) || is_replay_keyframe(key))
        location = -1;
    SaveDbNativeOption o;
    memset(&o, 0, sizeof(o));
    if (location < 0 || !(o.kind = native_value(native_get(group, key), &o.value))) { // read back the accepted value
        // Diagnostic (stance / button swap not kept across areas): every write the game makes that is not saved.
        static volatile uint32_t other_logged;
        char name[48] = "?";
        if (key)
            read_cstr((uint64_t)key, name, sizeof(name));
        if (__sync_fetch_and_add(&other_logged, 1) < 120)
            rs_log("OrbiSkate: [+%lu ms] native settings: write '%s' group 0x%lx location %d changed %d not saved", elapsed_ms(),
                   name, (unsigned long)group, location, (int)changed);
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
