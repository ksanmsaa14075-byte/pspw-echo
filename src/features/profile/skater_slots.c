// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

typedef void (*skater_slot_resize_fn)(uint64_t, uint32_t);
typedef void (*skater_slot_select_fn)(uint64_t, uint32_t);
typedef int32_t (*skater_slot_selected_fn)(uint64_t);

void maintain_skater_slots(void) {
#if defined(ADDR_SKATER_SLOT_RESIZE) && defined(ADDR_SKATER_SLOT_SELECT) && defined(ADDR_LOADOUT_SETTINGS_PTR)
    // Disabled path: ADDR_SKATER_SLOT_SELECTED (0x1b70ded) is not a real function entry and the
    // resize/select sequence crashed the game right after boot. Only runs if explicitly enabled.
    if (!cfg_enabled("unlock_slots"))
        return;

    uint64_t settings = stall_u64(g_base + ADDR_LOADOUT_SETTINGS_PTR);
    if (settings && settings != ~0ull && readable(settings, 0x60, NULL, NULL)) {
        *(volatile uint32_t *)(settings + 0x48) = 10; // MinSkaterLoadoutCount
        *(volatile uint32_t *)(settings + 0x4c) = 10; // MaxSkaterLoadoutCount
        *(volatile uint8_t *)(settings + 0x53) = 1;  // ForceOwnMaxSlots
    }

    uint64_t mgr = stall_u64(g_base + ADDR_LOADOUT_MANAGER);
    if (!mgr || mgr == ~0ull || !readable(mgr, 0x1b8, NULL, NULL))
        return;
    uint64_t model = stall_u64(mgr + 0x198);
    uint64_t slots = stall_u64(mgr + 0x1a8);
    if (!model || !slots || model == ~0ull || slots == ~0ull)
        return;

    uint32_t count = stall_u32(mgr + 0x150);
    static int s_logged_slots = 0;
    if (count < 10) {
        ((skater_slot_resize_fn)(g_base + ADDR_SKATER_SLOT_RESIZE))(mgr, 10);
        rs_log("OrbiSkate: [+%lu ms] skater_slots: resized manager 0x%lx slots from %u to 10",
               elapsed_ms(), (unsigned long)mgr, count);
    }

    int32_t selected = -1;
#if defined(ADDR_SKATER_SLOT_SELECTED)
    selected = ((skater_slot_selected_fn)(g_base + ADDR_SKATER_SLOT_SELECTED))(mgr);
#endif
    if (selected == -1) {
        ((skater_slot_select_fn)(g_base + ADDR_SKATER_SLOT_SELECT))(mgr, 0);
        rs_log("OrbiSkate: [+%lu ms] skater_slots: selected slot 0 on manager 0x%lx",
               elapsed_ms(), (unsigned long)mgr);
    } else if (!s_logged_slots) {
        s_logged_slots = 1;
        rs_log("OrbiSkate: [+%lu ms] skater_slots: active, count %u, selected slot %d",
               elapsed_ms(), stall_u32(mgr + 0x150), selected);
    }
#endif
}
