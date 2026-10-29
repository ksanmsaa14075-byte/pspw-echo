// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#if defined(ADDR_USER_VALUE_TYPE) // 1.29 only
// local_user_values=1: ReSkate local_user_settings (user_get_* / user_set_*), persistence part. The game already keeps
// each save service's values in memory offline (pending/confirmed maps read by rs_user_value_get), so on PS4 the
// getters stay native: the shared setter hook records every scalar value in the save database, and the client tick
// writes the saved values back once per service through the game's typed setters. notes/re/profile_user_values.md
static const char *const RS_USER_SERVICES[SAVE_DB_USER_SERVICES] = {"save_service_profile_settings", "save_service_profile",
                                                                   "save_service_audio"};
static volatile uint64_t g_user_services[SAVE_DB_USER_SERVICES]; // user value service of each save service, 0 unknown
typedef uint64_t (*user_value_save_fn)(uint64_t, const char *const *, const uint64_t *, const void *);
static Detour g_user_save_detour;
static volatile int g_user_save_hook_installed;

static void record_user_value(uint64_t service, const char *const *key, const uint64_t *value) {
    static volatile uint32_t logged;
    SaveDbUserValue v;
    memset(&v, 0, sizeof(v));
    v.service = -1;
    for (int i = 0; i < SAVE_DB_USER_SERVICES; i++)
        if (service && g_user_services[i] == service)
            v.service = i;
    uint64_t key_text = 0, obj = 0;
    if (!read_u64((uintptr_t)key, &key_text) || !read_u64((uintptr_t)value, &obj) ||
        !readable(obj + ADDR_USER_VALUE_TYPE, 0x18, NULL, NULL))
        return;
    read_cstr(key_text, v.key, sizeof(v.key));
    v.type = (int32_t)stall_u32(obj + ADDR_USER_VALUE_TYPE);
    uint64_t payload = obj + ADDR_USER_VALUE_PAYLOAD;
    if (v.type == 1)
        read_cstr(stall_u8(payload + 0xf) & 0x80 ? stall_u64(payload) : payload, v.text, sizeof(v.text));
    else if (v.type == 2)
        v.integer = (int64_t)stall_u64(payload);
    else if (v.type == 3)
        memcpy(&v.number, (const void *)payload, sizeof(v.number));
    else if (v.type == 4)
        v.integer = stall_u8(payload) != 0;
    int kept = v.service >= 0 && save_db_record_user_value(&v);
    if (__sync_add_and_fetch(&logged, 1) <= 200)
        rs_log("OrbiSkate: [+%lu ms] user value '%s' type %d service %d (0x%lx): %s", elapsed_ms(), v.key, (int)v.type,
               (int)v.service, (unsigned long)service, kept ? "saved" : "not saved");
}

static uint64_t user_value_save_hook(uint64_t service, const char *const *key, const uint64_t *value, const void *callback) {
    if (cfg_enabled("save_db"))
        record_user_value(service, key, value);
    return ((user_value_save_fn)g_user_save_detour.StubPtr)(service, key, value, callback);
}

void hook_user_value_save(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0x68  (17 bytes, no RIP use)
    static const uint8_t displaced[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                          0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x68};
    install_logging_hook("local_user_values", "user_value_save", &g_user_save_detour, (void *)user_value_save_hook,
                         displaced, sizeof(displaced), &g_user_save_hook_installed);
}

// log_user_get=1: read-only log of the user values the game reads (rs_user_value_get), once per key and service: where the game looks for
// DisableFTUE and what it finds there (console 2026-10-28: the game starts the quest tutorial at spawn although DisableFTUE is saved true).
typedef uint64_t (*user_value_get_fn)(uint64_t, uint64_t, const char *const *, uint64_t *, uint32_t);
static Detour g_user_get_detour;
static volatile int g_user_get_hook_installed;

static uint64_t user_value_get_hook(uint64_t out, uint64_t service, const char *const *key, uint64_t *value, uint32_t type) {
    static char seen[160][48];
    static volatile int count;
    uint64_t rc = ((user_value_get_fn)g_user_get_detour.StubPtr)(out, service, key, value, type);
    uint64_t key_text = 0;
    char name[48];
    if (!read_u64((uintptr_t)key, &key_text))
        return rc;
    read_cstr(key_text, name, sizeof(name));
    int svc = -1;
    for (int i = 0; i < SAVE_DB_USER_SERVICES; i++)
        if (service && g_user_services[i] == service)
            svc = i;
    char tag[56];
    snprintf(tag, sizeof(tag), "%d:%s", svc, name);
    for (int i = 0; i < count; i++)
        if (strcmp(seen[i], tag) == 0)
            return rc;
    if (count >= 160)
        return rc;
    snprintf(seen[count], sizeof(seen[count]), "%s", tag);
    __sync_fetch_and_add(&count, 1);
    uint64_t obj = 0;
    int found = value && read_u64((uintptr_t)value, &obj) && obj && readable(obj + ADDR_USER_VALUE_TYPE, 0x18, NULL, NULL);
    rs_log("OrbiSkate: [+%lu ms] user value read '%s' type %u service %d: %s%s", elapsed_ms(), name, type, svc,
           found ? "found" : "not found", found && type == 4 ? (stall_u8(obj + ADDR_USER_VALUE_PAYLOAD) ? " (true)" : " (false)") : "");
    return rc;
}

void hook_user_value_get(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0x58  (17 bytes, no RIP use)
    static const uint8_t displaced[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                          0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x58};
    install_logging_hook("log_user_get", "user_value_get", &g_user_get_detour, (void *)user_value_get_hook, displaced,
                         sizeof(displaced), &g_user_get_hook_installed);
}

// Game thread (client tick). Finds the three user value services, then gives each one its saved values once, through
// the typed setters (rs_user_set_*), with an empty callback: the game stores them in its pending map as if the player
// had just set them, and the save hook sees them unchanged.
void hydrate_user_values(void) {
    typedef uint64_t (*lookup_fn)(uint64_t);
    typedef void (*set_text_fn)(uint64_t, const char *const *, const char *, const void *);
    typedef void (*set_integer_fn)(uint64_t, const char *const *, int64_t, const void *);
    typedef void (*set_number_fn)(uint64_t, const char *const *, const void *, double);
    typedef void (*set_bool_fn)(uint64_t, const char *const *, int, const void *);
    static int state; // 0 unchecked, 1 functions verified, -1 refused
    static uint64_t lookup[SAVE_DB_USER_SERVICES], set_text, set_integer, set_number, set_bool;
    static uint64_t done[SAVE_DB_USER_SERVICES];
    static SaveDbUserValue values[SAVE_DB_MAX_USER_VALUES];
    if (!g_user_save_hook_installed || state < 0)
        return;
    if (state == 0) {
        for (int i = 0; i < SAVE_DB_USER_SERVICES; i++)
            lookup[i] = checked_function(RS_USER_SERVICES[i]);
        set_text = checked_function("user_set_string");
        set_integer = checked_function("user_set_integer");
        set_number = checked_function("user_set_number");
        set_bool = checked_function("user_set_bool");
        state = lookup[0] && lookup[1] && lookup[2] && set_text && set_integer && set_number && set_bool ? 1 : -1;
        if (state < 0) {
            rs_log("OrbiSkate: local_user_values: saved values are not loaded into the game");
            return;
        }
    }
    uint64_t backend = 0;
    if (!read_u64(g_base + ADDR_ENGINE_BACKEND_SERVICES, &backend) || !backend)
        return;
    int n = -2;
    for (int s = 0; s < SAVE_DB_USER_SERVICES; s++) {
        uint64_t save = ((lookup_fn)lookup[s])(backend);
        uint64_t service = save ? save + ADDR_SAVE_SERVICE_USER_VALUES : 0;
        g_user_services[s] = service;
        if (!service || done[s] == service)
            continue;
        if (n == -2)
            n = save_db_user_values(values, SAVE_DB_MAX_USER_VALUES);
        if (n < 0)
            return; // save thread still loading
        uint64_t callback[8] = {0}; // std::function manager (+0x30) null: no callback
        int count = 0;
        for (int i = 0; i < n; i++) {
            const SaveDbUserValue *v = &values[i];
            // 'options' bools (service 0) also go to profile_save, where the profile options are read (get_bool
            // 0x25c71a0); ReSkate's own "ReSkate.*" options are not game keys.
            if ((v->service != s && !(s == 1 && v->service == 0 && v->type == 4)) || strncmp(v->key, "ReSkate.", 8) == 0)
                continue;
            const char *key = v->key;
            if (v->type == 1)
                ((set_text_fn)set_text)(service, &key, v->text, callback);
            else if (v->type == 2)
                ((set_integer_fn)set_integer)(service, &key, v->integer, callback);
            else if (v->type == 3)
                ((set_number_fn)set_number)(service, &key, callback, v->number);
            else
                ((set_bool_fn)set_bool)(service, &key, v->integer != 0, callback);
            count++;
        }
        done[s] = service;
        rs_log("OrbiSkate: [+%lu ms] local_user_values: %s service 0x%lx, %d saved value(s) loaded", elapsed_ms(),
               RS_USER_SERVICES[s], (unsigned long)service, count);
    }
}
#else
void hook_user_value_save(void) { rs_log("OrbiSkate: local_user_values: no address for this game version"); }
void hook_user_value_get(void) {}
void hydrate_user_values(void) {}
#endif
