// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// local_gameplay_settings=1: ReSkate Extension/Settings/local_gameplay_settings.cpp. The game keeps the applied value of every
// gameplay setting (stance, button swap, trick toggles...) in a component of std::map trees, one per value type, and reads them
// through three small getters. Offline nothing saves them, so they fall back to their defaults at each level load.
// As ReSkate: the getters answer the saved value (gameplay_get_*), the setters (here the expression natives that write the
// applied maps, gameplay_set_*) save a player's edit and put the saved value in place of any other write. Both are replaced
// whole (short jumps or a RIP-relative load in their first 14 bytes, so no trampoline); the setters redo the game's own write
// through its map insert helpers. A write is the player's when a settings menu expression (ReSkate gameplay_expression_kind 1:
// key and 10-u32 layout) is running on that thread or ran in the last 2 s (nested expressions hide the outer one here).
// The known settings are also checked from the client tick, and the settings screen's bool map kept on the saved value.
// Saved in the native options table, location 3. Not ported: string settings. notes/re/profile_gameplay_settings.md

#if defined(ADDR_GAMEPLAY_MAP_BOOL)
#define GAMEPLAY_EDIT_WINDOW_MS 2000 // the client tick polls about twice a second
#define GAMEPLAY_LOCATION 3
#define GAMEPLAY_SLOTS 1024

typedef struct {
    uint32_t index;
    uint8_t kind, used, name_ok, have_last, saved_state; // saved_state: 0 not asked yet, 1 none, 2 saved
    double last, saved;
    char name[96];
} Slot;
static Slot g_slots[GAMEPLAY_SLOTS];
static volatile int g_lock;
#define RECENT 32
static struct {
    volatile uint32_t key;
    volatile unsigned long at;
} g_recent[RECENT];
static volatile uint32_t g_recent_next;
static volatile unsigned long g_user_edit_at; // last start or end of a settings menu expression, 0 never
static volatile uint32_t g_logged;
static volatile uint64_t g_component_seen; // component the last getter call got, for the log
static volatile int g_gameplay_installed;

static uint64_t find_node(uint64_t component, unsigned map, uint32_t index) {
    uint64_t header = component + map, node = *(const volatile uint64_t *)(header + 0x10), best = header;
    while (node) { // the game's own lookup: children [1] hold the smaller keys
        if (*(const volatile uint32_t *)(node + ADDR_GAMEPLAY_NODE_KEY) >= index) {
            best = node;
            node = *(const volatile uint64_t *)(node + 8);
        } else {
            node = *(const volatile uint64_t *)node;
        }
    }
    return best != header && index >= *(const volatile uint32_t *)(best + ADDR_GAMEPLAY_NODE_KEY) ? best : 0;
}

static double node_value(int kind, uint64_t node) {
    uint64_t at = node + ADDR_GAMEPLAY_NODE_VALUE;
    return kind == 1 ? (double)(*(const volatile uint8_t *)at != 0) : kind == 2 ? (double)*(const volatile int32_t *)at
                                                                                : (double)*(const volatile float *)at;
}

static void set_node_value(int kind, uint64_t node, double v) {
    uint64_t at = node + ADDR_GAMEPLAY_NODE_VALUE;
    if (kind == 1)
        *(volatile uint8_t *)at = v != 0;
    else if (kind == 2)
        *(volatile int32_t *)at = (int32_t)v;
    else
        *(volatile float *)at = (float)v;
}

// ReSkate gameplay_expression_kind == 1: the settings menu actions (Extension/Settings/local_gameplay_settings.cpp).
static const struct {
    uint32_t key, layout[10];
} USER_EDIT_EXPRESSIONS[] = {
    {0x6777763e, {112, 2696, 1010, 2329, 11, 0, 35, 1638514, 6881314, 66563}},
    {0xff4a234e, {80, 416, 184, 359, 6, 0, 6, 327698, 2949131, 1}},
    {0xff2662d5, {96, 2000, 661, 1338, 6, 0, 23, 983108, 5046294, 2}},
    {0x82c1331d, {64, 496, 202, 472, 9, 0, 5, 28, 1507339, 66305}},
    {0x6e9f5108, {96, 1928, 746, 1444, 11, 0, 14, 1638495, 7208982, 17041665}},
};

// 1 when `vm` runs one of the settings menu expressions with ReSkate's layout, 0 otherwise; *key_out gets its key (0 if none).
static int menu_expression(uint64_t vm, uint32_t *key_out, int log) {
    *key_out = 0;
    uint64_t instance = vm ? *(const volatile uint64_t *)(vm + ADDR_VM_INSTANCE) : 0;
    uint64_t resource = vm ? *(const volatile uint64_t *)(vm + ADDR_VM_RESOURCE) : 0;
    if (!instance || !resource || *(const volatile uint64_t *)instance != resource)
        return 0;
    uint32_t key = *key_out = *(const volatile uint32_t *)(resource + ADDR_EXPRESSION_KEY);
    for (size_t i = 0; i < sizeof(USER_EDIT_EXPRESSIONS) / sizeof(USER_EDIT_EXPRESSIONS[0]); i++) {
        if (USER_EDIT_EXPRESSIONS[i].key != key)
            continue;
        const volatile uint32_t *layout = (const volatile uint32_t *)(resource + ADDR_EXPRESSION_LAYOUT);
        int same = 1;
        for (int j = 0; j < 10; j++)
            same &= layout[j] == USER_EDIT_EXPRESSIONS[i].layout[j];
        static volatile uint32_t seen[sizeof(USER_EDIT_EXPRESSIONS) / sizeof(USER_EDIT_EXPRESSIONS[0])];
        if (log && __sync_fetch_and_add(&seen[i], 1) < 3)
            rs_log("OrbiSkate: [+%lu ms] gameplay settings: menu expression 0x%08x runs, layout %s (%u %u %u %u %u %u %u %u %u %u)",
                   elapsed_ms(), key, same ? "matches ReSkate" : "DIFFERS, ignored", layout[0], layout[1], layout[2], layout[3],
                   layout[4], layout[5], layout[6], layout[7], layout[8], layout[9]);
        return same;
    }
    return 0;
}

// Every expression the game runs (runtime/expressions.c), at its start (end 0) and end (end 1): a few reads and compares.
void gameplay_note_expression(uint64_t vm, int end) {
    uint32_t key;
    int menu = menu_expression(vm, &key, !end);
    if (!key)
        return;
    // Diagnostic: the last expressions run (consecutive duplicates skipped), logged with a change no menu expression explains.
    uint32_t r = g_recent_next;
    if (!end && g_recent[(r - 1) % RECENT].key != key) {
        g_recent[r % RECENT].key = key;
        g_recent[r % RECENT].at = elapsed_ms();
        g_recent_next = r + 1;
    }
    if (menu)
        g_user_edit_at = elapsed_ms();
}

static void log_unexplained_change(const Slot *s, double value) {
    static volatile uint32_t logged;
    if (__sync_fetch_and_add(&logged, 1) >= 40)
        return;
    unsigned long now = elapsed_ms(), edit = g_user_edit_at;
    char keys[256];
    int n = 0;
    keys[0] = 0;
    for (uint32_t i = 1; i <= RECENT && n < (int)sizeof(keys) - 16; i++) {
        uint32_t r = g_recent_next - i;
        if (now - g_recent[r % RECENT].at > 3000)
            break;
        n += snprintf(keys + n, sizeof(keys) - n, " %08x@-%lu", g_recent[r % RECENT].key, now - g_recent[r % RECENT].at);
    }
    rs_log("OrbiSkate: [+%lu ms] gameplay settings: '%s' %.3f -> %.3f not by a known menu expression (last one %ld ms ago),"
           " recent expressions:%s",
           now, s->name, s->last, value, edit ? (long)(now - edit) : -1L, keys);
}

// ReSkate gameplay_user_edit: a settings menu expression runs on this thread, or one ran in the last GAMEPLAY_EDIT_WINDOW_MS.
int gameplay_user_edit(void) {
    volatile uint64_t *slot = expression_slot();
    uint32_t key;
    if (slot && menu_expression(*slot, &key, 0))
        return 1;
    unsigned long at = g_user_edit_at;
    return at && elapsed_ms() - at <= GAMEPLAY_EDIT_WINDOW_MS;
}
#define user_edit gameplay_user_edit

// Called with g_lock held: a slot for a setting known by name and index (from the save), no game asset.
static Slot *slot_by_name(int kind, uint32_t index, const char *name) {
    uint32_t h = (index * 2654435761u + (uint32_t)kind) % GAMEPLAY_SLOTS;
    for (int probe = 0; probe < GAMEPLAY_SLOTS; probe++, h = (h + 1) % GAMEPLAY_SLOTS) {
        Slot *s = &g_slots[h];
        if (s->used && s->index == index && s->kind == kind)
            return s;
        if (s->used)
            continue;
        s->used = 1;
        s->index = index;
        s->kind = (uint8_t)kind;
        snprintf(s->name, sizeof(s->name), "%s", name);
        s->name_ok = 1;
        return s;
    }
    return NULL;
}

// Called with g_lock held.
static Slot *slot_for(int kind, uint32_t index, uint64_t asset) {
    uint32_t h = (index * 2654435761u + (uint32_t)kind) % GAMEPLAY_SLOTS;
    for (int probe = 0; probe < GAMEPLAY_SLOTS; probe++, h = (h + 1) % GAMEPLAY_SLOTS) {
        Slot *s = &g_slots[h];
        if (s->used && s->index == index && s->kind == kind)
            return s;
        if (s->used)
            continue;
        s->used = 1;
        s->index = index;
        s->kind = (uint8_t)kind;
        uint64_t name = 0;
        s->name_ok = readable(asset + ADDR_GAMEPLAY_ASSET_NAME, 8, NULL, NULL) &&
                     (name = *(const volatile uint64_t *)(asset + ADDR_GAMEPLAY_ASSET_NAME)) &&
                     readable(name, 2, NULL, NULL);
        if (s->name_ok) {
            read_cstr(name, s->name, sizeof(s->name));
            for (const char *c = s->name; *c; c++)
                if ((unsigned char)*c < 33 || *c == 127)
                    s->name_ok = 0;
            s->name_ok = s->name_ok && s->name[0];
        }
        if (__sync_fetch_and_add(&g_logged, 1) < 60) {
            rs_log("OrbiSkate: [+%lu ms] gameplay settings: kind %d index %u name %s", elapsed_ms(), kind, index,
                   s->name_ok ? s->name : "(unreadable)");
            if (!s->name_ok && readable(asset + 0x50, 0x30, NULL, NULL))
                dump_bytes("gameplay setting asset +0x50", asset + 0x50, 0x30);
        }
        return s;
    }
    return NULL;
}

// Called with g_lock held.
static void resolve_saved(Slot *s, int kind) {
    if (s->saved_state != 0)
        return;
    SaveDbNativeOption o;
    int r = save_db_native_option(GAMEPLAY_LOCATION, s->name, &o);
    if (r >= 0) {
        s->saved_state = r == 1 && o.kind == kind ? 2 : 1;
        s->saved = o.value;
    }
}

// Called with g_lock held: saves a player's value, and the setting's index so the next boot finds it without a game read.
static void save_value(Slot *s, int kind, double before, double value, uint32_t index, const char *how) {
    SaveDbNativeOption o;
    memset(&o, 0, sizeof(o));
    o.location = GAMEPLAY_LOCATION;
    o.kind = kind;
    o.value = value;
    snprintf(o.key, sizeof(o.key), "%s", s->name);
    int kept = save_db_record_native_option(&o);
    if (kept) {
        s->saved_state = 2;
        s->saved = value;
        memset(&o, 0, sizeof(o));
        o.location = GAMEPLAY_LOCATION;
        o.kind = 2;
        o.value = index;
        snprintf(o.key, sizeof(o.key), "#index:%s", s->name);
        save_db_record_native_option(&o);
    }
    static volatile uint32_t saved_logged;
    if (__sync_fetch_and_add(&saved_logged, 1) < 80)
        rs_log("OrbiSkate: [+%lu ms] gameplay settings: '%s' %.3f -> %.3f %s, %s", elapsed_ms(), s->name, before, value, how,
               kept ? "saved" : "not saved");
}

// Called with g_lock held: compares the node's value with what was seen last time and with the saved value.
static double evaluate(Slot *s, int kind, uint64_t component, uint64_t node, uint32_t index) {
    double value = node_value(kind, node);
    if (!s || !s->name_ok)
        return value;
    resolve_saved(s, kind);
    int changed = s->have_last && value != s->last;
    int edit = changed && user_edit();
    if (changed && !edit)
        log_unexplained_change(s, value);
    // The menu action itself is often the first read of a setting (console 2026-10-29: egf_invertxaonboard first seen 25 ms
    // after menu expression 0x6777763e, already changed): with nothing saved yet, that value is the player's.
    int first_edit = !s->have_last && s->saved_state == 1 && user_edit();
    if (edit || first_edit) {
        save_value(s, kind, s->last, value, index, first_edit ? "by the settings menu (first read)" : "by the settings menu");
    } else if (s->saved_state == 2 && value != s->saved) {
        set_node_value(kind, node, s->saved);
        static volatile uint32_t restored_logged;
        if (__sync_fetch_and_add(&restored_logged, 1) < 80)
            rs_log("OrbiSkate: [+%lu ms] gameplay settings: '%s' %.3f -> %.3f restored (%s)", elapsed_ms(), s->name, value, s->saved,
                   changed ? "changed by the game" : "first read");
        value = s->saved;
    }
    // The settings screen shows the pending bool map, which the game also resets at each level load (console 2026-10-29: the
    // X/Square swaps shown "Oui" again while their applied value was restored): keep it on the saved value too.
    uint64_t pending = kind == 1 && s->saved_state == 2 && !user_edit() ? find_node(component, ADDR_GAMEPLAY_MAP_PENDING_BOOL, index) : 0;
    if (pending && node_value(1, pending) != s->saved) {
        set_node_value(1, pending, s->saved);
        static volatile uint32_t pending_logged;
        if (__sync_fetch_and_add(&pending_logged, 1) < 80)
            rs_log("OrbiSkate: [+%lu ms] gameplay settings: '%s' shown value put back to %.3f", elapsed_ms(), s->name, s->saved);
    }
    s->last = value;
    s->have_last = 1;
    return value;
}

static double filtered(int kind, unsigned map, uint64_t component, const uint64_t *ref) {
    uint64_t asset = *(const volatile uint64_t *)ref & ~4ull;
    if (!asset)
        return 0;
    uint32_t index = *(const volatile uint32_t *)(asset + ADDR_GAMEPLAY_ASSET_INDEX);
    uint64_t node = find_node(component, map, index);
    if (!node)
        return 0;
    if (!cfg_enabled("save_db"))
        return node_value(kind, node);
    while (__sync_lock_test_and_set(&g_lock, 1))
        ;
    g_component_seen = component;
    double value = evaluate(slot_for(kind, index, asset), kind, component, node, index);
    __sync_lock_release(&g_lock);
    return value;
}

// The settings component, from the realm map (see addr.h), 0 while the game has none.
static uint64_t realm_component(void) {
    uint64_t sentinel = g_base + ADDR_REALM_MAP_SENTINEL, node = *(const volatile uint64_t *)(g_base + ADDR_REALM_MAP_ROOT), best = sentinel;
    const int32_t key = ADDR_GAMEPLAY_REALM_KEY;
    while (node) {
        if (*(const volatile int32_t *)(node + 0x20) >= key) {
            best = node;
            node = *(const volatile uint64_t *)(node + 8);
        } else {
            node = *(const volatile uint64_t *)node;
        }
    }
    if (best == sentinel || key < *(const volatile int32_t *)(best + 0x20))
        return 0;
    uint64_t entity = *(const volatile uint64_t *)(best + 0x28);
    uint32_t offset = *(const volatile uint32_t *)(g_base + ADDR_GAMEPLAY_COMPONENT_OFFSET);
    return entity && *(const volatile uint8_t *)(entity + offset + ADDR_GAMEPLAY_COMPONENT_FLAG) ? entity + offset : 0;
}

static const unsigned MAPS[4] = {0, ADDR_GAMEPLAY_MAP_BOOL, ADDR_GAMEPLAY_MAP_INT, ADDR_GAMEPLAY_MAP_NUMBER};

// Game thread (client tick, about twice a second). The game rarely reads these settings through its getters, so the settings
// already known (read once, or saved with their index) are checked here against the component found from the realm map.
void gameplay_settings_tick(void) {
    static SaveDbNativeOption saved[SAVE_DB_MAX_NATIVE_OPTIONS];
    static int state; // 0 not seeded, 1 seeded, -1 off
    if (state < 0 || !g_gameplay_installed || !cfg_enabled("save_db"))
        return;
    uint64_t component = realm_component();
    if (!component)
        return;
    static uint64_t logged_component;
    if (component != logged_component) {
        logged_component = component;
        rs_log("OrbiSkate: [+%lu ms] gameplay settings: component %lx from the realm map, last seen by a getter %lx", elapsed_ms(),
               (unsigned long)component, (unsigned long)g_component_seen);
    }
    while (__sync_lock_test_and_set(&g_lock, 1))
        ;
    if (state == 0) {
        int n = save_db_native_list(GAMEPLAY_LOCATION, saved, SAVE_DB_MAX_NATIVE_OPTIONS);
        if (n >= 0) {
            for (int i = 0; i < n; i++) {
                if (strncmp(saved[i].key, "#index:", 7) != 0)
                    continue;
                for (int j = 0; j < n; j++) {
                    if (strcmp(saved[j].key, saved[i].key + 7) != 0 || saved[j].kind < 1 || saved[j].kind > 3)
                        continue;
                    Slot *s = slot_by_name(saved[j].kind, (uint32_t)saved[i].value, saved[j].key);
                    if (s)
                        rs_log("OrbiSkate: [+%lu ms] gameplay settings: known from the save: kind %d index %u name %s", elapsed_ms(),
                               (int)saved[j].kind, s->index, s->name);
                }
            }
            state = 1;
        }
    }
    for (int i = 0; i < GAMEPLAY_SLOTS; i++) {
        Slot *s = &g_slots[i];
        if (!s->used || !s->name_ok)
            continue;
        uint64_t node = find_node(component, MAPS[s->kind], s->index);
        if (node)
            evaluate(s, s->kind, component, node, s->index);
    }
    __sync_lock_release(&g_lock);
}

// ReSkate gameplay_set_*: the expression natives that write the applied maps (bool 0x21454d0, int 0x2145760, number 0x21459f0),
// redone here. The game finds the component the same way (realm map) and inserts a missing key through its map helper.
typedef void (*emplace_fn)(uint64_t *out, uint64_t header, uint64_t hint, const uint32_t *key);
static uint64_t g_emplace[4];

static void gameplay_set(int kind, const uint64_t *ref, double value) {
    uint64_t asset = *(const volatile uint64_t *)ref & ~4ull;
    if (!asset)
        return;
    uint64_t component = realm_component();
    if (!component) {
        static volatile uint32_t logged;
        if (__sync_fetch_and_add(&logged, 1) < 5)
            rs_log("OrbiSkate: [+%lu ms] gameplay settings: write without a settings component, dropped", elapsed_ms());
        return;
    }
    uint32_t index = *(const volatile uint32_t *)(asset + ADDR_GAMEPLAY_ASSET_INDEX);
    int user = user_edit();
    while (__sync_lock_test_and_set(&g_lock, 1))
        ;
    Slot *s = cfg_enabled("save_db") ? slot_for(kind, index, asset) : NULL;
    if (s && s->name_ok) {
        resolve_saved(s, kind);
        if (user) {
            save_value(s, kind, s->have_last ? s->last : value, value, index, "set by the settings menu");
        } else if (s->saved_state == 2 && value != s->saved) {
            static volatile uint32_t kept_logged;
            if (__sync_fetch_and_add(&kept_logged, 1) < 80)
                rs_log("OrbiSkate: [+%lu ms] gameplay settings: '%s' game write %.3f replaced by the saved %.3f", elapsed_ms(), s->name,
                       value, s->saved);
            value = s->saved;
        }
    }
    uint64_t header = component + MAPS[kind], node = *(const volatile uint64_t *)(header + 0x10), best = header;
    while (node) {
        if (*(const volatile uint32_t *)(node + ADDR_GAMEPLAY_NODE_KEY) >= index) {
            best = node;
            node = *(const volatile uint64_t *)(node + 8);
        } else {
            node = *(const volatile uint64_t *)node;
        }
    }
    if (best == header || index < *(const volatile uint32_t *)(best + ADDR_GAMEPLAY_NODE_KEY)) {
        uint64_t out[2] = {0, 0};
        ((emplace_fn)g_emplace[kind])(out, header, best, &index);
        best = out[0];
    }
    if (best)
        set_node_value(kind, best, value);
    if (s) {
        s->last = value;
        s->have_last = 1;
    }
    __sync_lock_release(&g_lock);
}

static void set_bool_native(const uint64_t *ref, uint8_t value) { gameplay_set(1, ref, value != 0); }
static void set_int_native(const uint64_t *ref, int32_t value) { gameplay_set(2, ref, value); }
static void set_number_native(const uint64_t *ref, float value) { gameplay_set(3, ref, value); }

static uint8_t get_bool_hook(uint64_t component, const uint64_t *ref) {
    return filtered(1, ADDR_GAMEPLAY_MAP_BOOL, component, ref) != 0;
}
static int32_t get_int_hook(uint64_t component, const uint64_t *ref) {
    return (int32_t)filtered(2, ADDR_GAMEPLAY_MAP_INT, component, ref);
}
static float get_number_hook(uint64_t component, const uint64_t *ref) {
    return (float)filtered(3, ADDR_GAMEPLAY_MAP_NUMBER, component, ref);
}

static void replace(const char *site_name, void *hook) {
    const AddrSite *site = find_site(site_name);
    if (!site) {
        rs_log("OrbiSkate: local_gameplay_settings: no '%s' address for this game version", site_name);
        return;
    }
    uintptr_t at = g_base + site->offset;
    uint8_t jump[12] = {0x48, 0xb8}; // movabs rax, hook; jmp rax
    memcpy(jump + 2, &hook, 8);
    jump[10] = 0xff;
    jump[11] = 0xe0;
    apply_patch(site_name, "local_gameplay_settings", at, site->bytes, site->length, at, jump, sizeof(jump));
}

void hook_gameplay_settings(void) {
    if (!cfg_enabled("save_db"))
        return;
    replace("gameplay_get_bool", (void *)get_bool_hook);
    replace("gameplay_get_int", (void *)get_int_hook);
    replace("gameplay_get_number", (void *)get_number_hook);
    g_gameplay_installed = 1;
    g_track_expressions = 1; // gameplay_user_edit reads the running expression of the calling thread
    g_emplace[1] = checked_function("gameplay_map_insert_bool");
    g_emplace[2] = checked_function("gameplay_map_insert_int");
    g_emplace[3] = checked_function("gameplay_map_insert_number");
    if (g_emplace[1] && g_emplace[2] && g_emplace[3]) {
        replace("gameplay_set_bool", (void *)set_bool_native);
        replace("gameplay_set_int", (void *)set_int_native);
        replace("gameplay_set_number", (void *)set_number_native);
    }
}
#else
int gameplay_user_edit(void) { return 0; }
void gameplay_note_expression(uint64_t vm, int end) {}
void gameplay_settings_tick(void) {}
void hook_gameplay_settings(void) { rs_log("OrbiSkate: local_gameplay_settings: no address for this game version"); }
#endif
