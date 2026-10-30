// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#if defined(ADDR_NATIVE_CONNECTED_A)
static const struct {
    uint32_t key, layout[10];
} RS_TRIGGER_GRAPHS[] = {
    {0xe988e00a, {176, 2136, 718, 2441, 12, 0, 25, 1638575, 4063243, 16845056}}, // EntitlementTrigger.Activate
    {0xb8fdb421, {176, 2136, 718, 2440, 12, 0, 25, 1966254, 4063254, 16845056}}, // EntitlementTrigger.OnEntitlementsChanged
};
#define RS_PROFILE_SAVE_HASH 0x65e228bdu

static int in_trigger_graph(int gate) {
    volatile uint64_t *slot = expression_slot();
    uint64_t vm = slot ? *slot : 0;
    if (!vm)
        return 0;
    uint64_t resource = *(const volatile uint64_t *)(vm + ADDR_VM_RESOURCE);
    if (!resource)
        return 0;
    uint32_t key = *(const volatile uint32_t *)(resource + ADDR_EXPRESSION_KEY);
    for (size_t i = 0; i < sizeof(RS_TRIGGER_GRAPHS) / sizeof(RS_TRIGGER_GRAPHS[0]); i++) {
        if (key != RS_TRIGGER_GRAPHS[i].key || stall_u64(stall_u64(vm + ADDR_VM_INSTANCE)) != resource ||
            !readable(resource + ADDR_EXPRESSION_LAYOUT, 40, NULL, NULL) ||
            memcmp((const void *)(resource + ADDR_EXPRESSION_LAYOUT), RS_TRIGGER_GRAPHS[i].layout, 40) != 0)
            continue;
        static volatile uint32_t logged;
        uint32_t bit = 1u << (i * 2 + gate);
        if (!(__sync_fetch_and_or(&logged, bit) & bit))
            rs_log("OrbiSkate: [+%lu ms] triggers: %s answered ready for %s", elapsed_ms(), gate ? "save service" : "connection",
                   i ? "EntitlementTrigger.OnEntitlementsChanged" : "EntitlementTrigger.Activate");
        return 1;
    }
    return 0;
}

typedef uint8_t (*connected_a_fn)(uint64_t, uint8_t **);
typedef uint8_t (*connected_b_fn)(uint8_t *);
typedef uint8_t (*save_ready_a_fn)(uint64_t, uint8_t **, const int32_t **);
typedef uint8_t (*save_ready_b_fn)(const int32_t *, uint8_t *);

static uint8_t connected_a(uint64_t ctx, uint8_t **out) {
    if (in_trigger_graph(0))
        return **out = 1;
    note_offline_answer("connected");
    return ((connected_a_fn)(g_base + ADDR_NATIVE_CONNECTED_A_FN))(ctx, out);
}

static uint8_t connected_b(uint8_t *out) {
    if (in_trigger_graph(0))
        return *out = 1;
    note_offline_answer("connected");
    return ((connected_b_fn)(g_base + ADDR_NATIVE_CONNECTED_B_FN))(out);
}

static uint8_t save_ready_a(uint64_t ctx, uint8_t **out, const int32_t **hash) {
    if ((uint32_t)**hash == RS_PROFILE_SAVE_HASH && in_trigger_graph(1))
        return **out = 1;
    note_offline_answer("service ready");
    return ((save_ready_a_fn)(g_base + ADDR_NATIVE_SAVE_READY_A_FN))(ctx, out, hash);
}

static uint8_t save_ready_b(const int32_t *hash, uint8_t *out) {
    if ((uint32_t)*hash == RS_PROFILE_SAVE_HASH && in_trigger_graph(1))
        return *out = 1;
    note_offline_answer("service ready");
    return ((save_ready_b_fn)(g_base + ADDR_NATIVE_SAVE_READY_B_FN))(hash, out);
}

#if defined(ADDR_NATIVE_PROFILE_SAVE_READY_A)
// The fixed-hash native (PC trigger_session_contract): on 1.29 EntitlementTrigger calls this record, not the hashed one
// above (the run of 2026-10-23 logged the connection gate only, never the save service one).
typedef uint8_t (*profile_ready_a_fn)(uint64_t, uint8_t **);
typedef uint8_t (*profile_ready_b_fn)(uint8_t *);

static uint8_t profile_ready_a(uint64_t ctx, uint8_t **out) {
    if (in_trigger_graph(1))
        return **out = 1;
    note_offline_answer("profile save ready");
    return ((profile_ready_a_fn)(g_base + ADDR_NATIVE_PROFILE_SAVE_READY_A_FN))(ctx, out);
}

static uint8_t profile_ready_b(uint8_t *out) {
    if (in_trigger_graph(1))
        return *out = 1;
    note_offline_answer("profile save ready");
    return ((profile_ready_b_fn)(g_base + ADDR_NATIVE_PROFILE_SAVE_READY_B_FN))(out);
}
#define RS_TRIGGER_SLOTS 6
#else
#define RS_TRIGGER_SLOTS 4
#endif

// Needs the expression hooks (starter_loadout=1), which record the running VM.
void patch_trigger_natives(void) {
    static const struct {
        uint64_t slot, expected;
        void *hook;
    } slots[RS_TRIGGER_SLOTS] = {
        {ADDR_NATIVE_CONNECTED_A, ADDR_NATIVE_CONNECTED_A_FN, (void *)connected_a},
        {ADDR_NATIVE_CONNECTED_B, ADDR_NATIVE_CONNECTED_B_FN, (void *)connected_b},
        {ADDR_NATIVE_SAVE_READY_A, ADDR_NATIVE_SAVE_READY_A_FN, (void *)save_ready_a},
        {ADDR_NATIVE_SAVE_READY_B, ADDR_NATIVE_SAVE_READY_B_FN, (void *)save_ready_b},
#if defined(ADDR_NATIVE_PROFILE_SAVE_READY_A)
        {ADDR_NATIVE_PROFILE_SAVE_READY_A, ADDR_NATIVE_PROFILE_SAVE_READY_A_FN, (void *)profile_ready_a},
        {ADDR_NATIVE_PROFILE_SAVE_READY_B, ADDR_NATIVE_PROFILE_SAVE_READY_B_FN, (void *)profile_ready_b},
#endif
    };
    if (!cfg_enabled("local_triggers") || !g_expr_hook_installed || !g_expr_profiled_hook_installed) {
        rs_log("OrbiSkate: local_triggers disabled (local_triggers=0 or expression hooks not installed)");
        return;
    }
    for (int i = 0; i < RS_TRIGGER_SLOTS; i++) {
        uint64_t at = g_base + slots[i].slot;
        if (!readable(at, 8, NULL, NULL) || stall_u64(at) != g_base + slots[i].expected) {
            rs_log("OrbiSkate: local_triggers: native slot 0x%lx holds 0x%lx, expected 0x%lx: nothing patched",
                   (unsigned long)slots[i].slot, (unsigned long)(stall_u64(at) - g_base), (unsigned long)slots[i].expected);
            return;
        }
    }
    g_track_expressions = 1;
    __sync_synchronize();
    for (int i = 0; i < RS_TRIGGER_SLOTS; i++)
        *(volatile uint64_t *)(g_base + slots[i].slot) = (uint64_t)slots[i].hook;
    rs_log("OrbiSkate: local_triggers: %d native adapters replaced", RS_TRIGGER_SLOTS);
}
#else
void patch_trigger_natives(void) { rs_log("OrbiSkate: local_triggers: no address for this game version"); }
#endif
