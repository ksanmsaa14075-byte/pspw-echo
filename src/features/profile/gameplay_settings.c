// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// local_gameplay_settings=1: ReSkate Extension/Settings/local_gameplay_settings.cpp. The game keeps the applied value of every
// gameplay setting (stance, button swap, trick toggles...) in a component of std::map trees, one per value type, and reads them
// through three small getters. Offline nothing saves them, so they fall back to their defaults at each level load.
// The getters are replaced whole (their prologue holds short jumps, so no trampoline): each one still does the original lookup,
// then (1) a value the game changed while the player is in the world is saved (location 3 of the native options table), and
// (2) a value changed by the game's own initialization is put back to the saved one, written straight into the map node.
// Not ported: the setters (inlined by the compiler on this platform), string settings, ReSkate's user-edit detection (replaced
// by "the world has been loaded for GAMEPLAY_SETTLE_MS"). notes/re/profile_gameplay_settings.md

#if defined(ADDR_GAMEPLAY_MAP_BOOL)
#define GAMEPLAY_SETTLE_MS 10000
#define GAMEPLAY_LOCATION 3
#define GAMEPLAY_SLOTS 1024
#define CLIENT_IN_WORLD 13

extern volatile uint64_t g_client; // runtime/client_tick.c, set by the first client tick

typedef struct {
    uint32_t index;
    uint8_t kind, used, name_ok, have_last, saved_state; // saved_state: 0 not asked yet, 1 none, 2 saved
    double last, saved;
    char name[96];
} Slot;
static Slot g_slots[GAMEPLAY_SLOTS];
static volatile int g_lock;
static volatile unsigned long g_unsettled_at;
static volatile uint32_t g_logged;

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

static int world_settled(void) {
    uint64_t client = g_client;
    unsigned long now = elapsed_ms();
    if (client && *(const volatile uint32_t *)(client + ADDR_CLIENT_STATE) != CLIENT_IN_WORLD)
        g_unsettled_at = now;
    return client && now - g_unsettled_at >= GAMEPLAY_SETTLE_MS;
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

static double filtered(int kind, unsigned map, uint64_t component, const uint64_t *ref) {
    uint64_t asset = *(const volatile uint64_t *)ref & ~4ull;
    if (!asset)
        return 0;
    uint32_t index = *(const volatile uint32_t *)(asset + ADDR_GAMEPLAY_ASSET_INDEX);
    uint64_t node = find_node(component, map, index);
    if (!node)
        return 0;
    double value = node_value(kind, node);
    if (!cfg_enabled("save_db"))
        return value;
    while (__sync_lock_test_and_set(&g_lock, 1))
        ;
    Slot *s = slot_for(kind, index, asset);
    if (s && s->name_ok) {
        if (s->saved_state == 0) {
            SaveDbNativeOption o;
            int r = save_db_native_option(GAMEPLAY_LOCATION, s->name, &o);
            if (r >= 0) {
                s->saved_state = r == 1 && o.kind == kind ? 2 : 1;
                s->saved = o.value;
            }
        }
        int changed = s->have_last && value != s->last;
        if (changed && world_settled()) {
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
            }
            static volatile uint32_t saved_logged;
            if (__sync_fetch_and_add(&saved_logged, 1) < 80)
                rs_log("OrbiSkate: [+%lu ms] gameplay settings: '%s' %.3f -> %.3f %s", elapsed_ms(), s->name, s->last, value,
                       kept ? "saved" : "not saved");
        } else if (s->saved_state == 2 && value != s->saved) {
            set_node_value(kind, node, s->saved);
            static volatile uint32_t restored_logged;
            if (__sync_fetch_and_add(&restored_logged, 1) < 80)
                rs_log("OrbiSkate: [+%lu ms] gameplay settings: '%s' %.3f -> %.3f restored", elapsed_ms(), s->name, value,
                       s->saved);
            value = s->saved;
        }
        s->last = value;
        s->have_last = 1;
    }
    __sync_lock_release(&g_lock);
    return value;
}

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
    g_unsettled_at = elapsed_ms();
    replace("gameplay_get_bool", (void *)get_bool_hook);
    replace("gameplay_get_int", (void *)get_int_hook);
    replace("gameplay_get_number", (void *)get_number_hook);
}
#else
void hook_gameplay_settings(void) { rs_log("OrbiSkate: local_gameplay_settings: no address for this game version"); }
#endif
