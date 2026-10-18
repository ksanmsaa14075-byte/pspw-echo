// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// board_wear=1: ReSkate Extension/Progression/board_wear.cpp. Offline the ownable-context resolve fails, so the authored
// UpdateBoardWear graph takes its "no saved wear" branch on every tick and SetFields writes 32 zero bytes over the six
// wear floats (skater-observer component +0x120) before accumulating: wear never exceeds one tick's increment. While one
// of the two graphs runs, that exact write is dropped. The graph only runs with DingoAdvanceSettings.BoardWearEnabled,
// set by engine_settings.c under the same key. notes/re/progression_board_wear.md

#if defined(ADDR_SET_FIELDS_SLOT)
#define RS_BOARD_WEAR_OFFSET 0x120
static const uint32_t RS_BOARD_WEAR_GRAPHS[2] = {0x73271441, 0x81d6d4c8};

typedef void (*set_fields_fn)(uint64_t, uint64_t, uint64_t *);

static uint32_t running_graph_key(void) {
    volatile uint64_t *slot = expression_slot();
    uint64_t vm = slot ? *slot : 0;
    uint64_t resource = vm ? stall_u64(vm + ADDR_VM_RESOURCE) : 0;
    return resource && stall_u64(stall_u64(vm + ADDR_VM_INSTANCE)) == resource ? stall_u32(resource + ADDR_EXPRESSION_KEY) : 0;
}

// One field at the wear block whose incoming 32 bytes are all zero (argument layout: notes/re/progression_board_wear.md).
static int is_wear_reset(const uint64_t *args) {
    if (!readable((uint64_t)args, 8 * 8, NULL, NULL) || !args[3] || !args[4] || !args[5] || !args[7] ||
        stall_u8(args[4]) != 1 || stall_u32(args[5]) - stall_u32(args[3]) != RS_BOARD_WEAR_OFFSET ||
        !readable(args[7], 32, NULL, NULL))
        return 0;
    for (int i = 0; i < 32; i++)
        if (((const volatile uint8_t *)args[7])[i])
            return 0;
    return 1;
}

static void set_fields_hook(uint64_t a, uint64_t b, uint64_t *args) {
    if (is_wear_reset(args)) {
        uint32_t key = running_graph_key();
        if (key == RS_BOARD_WEAR_GRAPHS[0] || key == RS_BOARD_WEAR_GRAPHS[1]) {
            static volatile uint32_t held;
            if (__sync_fetch_and_add(&held, 1) == 0)
                rs_log("OrbiSkate: [+%lu ms] board_wear: holding the per-tick reset of the wear block (graph 0x%08x)",
                       elapsed_ms(), key);
            return;
        }
        static volatile uint32_t other; // same write shape from another graph: forwarded, logged for the test
        if (__sync_fetch_and_add(&other, 1) < 4)
            rs_log("OrbiSkate: [+%lu ms] board_wear: zero write at +0x120 from graph 0x%08x, forwarded", elapsed_ms(), key);
    }
    ((set_fields_fn)(g_base + ADDR_SET_FIELDS_FN))(a, b, args);
}

// Needs the expression hooks (starter_loadout=1), which record the running VM.
void patch_board_wear(void) {
    if (!cfg_enabled("board_wear") || !g_expr_hook_installed || !g_expr_profiled_hook_installed) {
        rs_log("OrbiSkate: board_wear disabled (board_wear=0 or expression hooks not installed)");
        return;
    }
    uint64_t slot = g_base + ADDR_SET_FIELDS_SLOT;
    if (!checked_function("set_fields_row") || !checked_function("set_fields") ||
        stall_u64(slot) != g_base + ADDR_SET_FIELDS_FN) {
        rs_log("OrbiSkate: board_wear: SetFields row holds 0x%lx, expected 0x%lx: nothing patched",
               (unsigned long)(stall_u64(slot) - g_base), (unsigned long)ADDR_SET_FIELDS_FN);
        return;
    }
    g_track_expressions = 1;
    __sync_synchronize();
    uint64_t expected = g_base + ADDR_SET_FIELDS_FN, hook = (uint64_t)set_fields_hook;
    apply_patch("board_wear", "board_wear", slot, (const uint8_t *)&expected, 8, slot, (const uint8_t *)&hook, 8);
}
#else
void patch_board_wear(void) { rs_log("OrbiSkate: board_wear: no address for this game version"); }
#endif
