// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// Local-profile readiness, as ReSkate's entitlements_ready_hook (true once the profile is active) and load_events_hook
// (hydrate, then ready) do for a profile with no saved data. On PS4 both "ready" reads are inlined (mgr+0x220: 5 sites,
// notes/re/profile_entitlements.md; mgr+0xc8 in 1.30, notes/re/profile_play_events.md), so set the byte the server
// response would set (rs_entitlements_on_response / rs_play_event_on_load write 1). Each manager is rebuilt with 0 per level
// context, so this runs every tick while present and 0. Game thread only.
void set_ready_byte(const char *name, uint64_t mgr, uint64_t present_off, uint64_t ready_off) {
    static uint64_t logged[2];
    if (stall_u8(mgr + present_off) != 1 || stall_u8(mgr + ready_off) != 0)
        return;
    *(volatile uint8_t *)(mgr + ready_off) = 1;
    int k = name[0] == 'e';
    if (logged[k] != mgr) {
        logged[k] = mgr;
        rs_log("OrbiSkate: [+%lu ms] %s: manager 0x%lx, +0x%lx set to 1 (was 0)", elapsed_ms(), name, (unsigned long)mgr,
               (unsigned long)ready_off);
    }
}

// The entitlement request/response end with rs_cgm_on_entitlements_ready(cgm): once ready, it clears cgm+0x358 and sends
// the client game manager's message. The request ran at boot before the byte above was set, and offline no response comes:
// call it as they do. Game thread only.
typedef void (*cgm_notify_fn)(uint64_t);
void notify_entitlements(uint64_t ent) {
    static int refused;
    uint64_t cgm = stall_u64(g_base + ADDR_CLIENT_GAME_MANAGER);
    if (refused || !cgm || cgm == ~0ull || stall_u8(ent + ADDR_ENTITLEMENTS_READY) != 1 ||
        stall_u8(cgm + ADDR_CGM_WAIT_ENTITLEMENTS) != 1)
        return;
    const AddrSite *site = find_site("cgm_on_entitlements_ready");
    uint64_t fn = g_base + site->offset;
    if (memcmp((const void *)fn, site->bytes, site->length) != 0) {
        refused = 1;
        rs_log("OrbiSkate: notify_entitlements: bytes MISMATCH, nothing called");
        return;
    }
    rs_log("OrbiSkate: [+%lu ms] notify_entitlements: cgm 0x%lx +0x358 = 1, +0x2c0 0x%lx, +0x2d8 0x%lx, calling", elapsed_ms(),
           (unsigned long)cgm, (unsigned long)stall_u64(cgm + 0x2c0), (unsigned long)stall_u64(cgm + 0x2d8));
    ((cgm_notify_fn)fn)(cgm);
    refused = stall_u8(cgm + ADDR_CGM_WAIT_ENTITLEMENTS) != 0; // its own manager lookup said no: do not call every tick
    rs_log("OrbiSkate: [+%lu ms] notify_entitlements: returned, +0x358 = %lu%s", elapsed_ms(),
           (unsigned long)stall_u8(cgm + ADDR_CGM_WAIT_ENTITLEMENTS), refused ? ", not called again" : "");
}

void local_profile_ready(uint64_t client) {
    uint64_t ctx = stall_u64(client + ADDR_CLIENT_CONTEXT);
    uint64_t ent = ctx + stall_u32(g_base + ADDR_CONTEXT_ENTITLEMENTS_OFFSET);
    if (cfg_enabled("local_entitlements")) {
        set_ready_byte("entitlements", ent, ADDR_ENTITLEMENTS_PRESENT, ADDR_ENTITLEMENTS_READY);
        if (cfg_enabled("notify_entitlements"))
            notify_entitlements(ent);
    }
    if (cfg_enabled("local_play_events"))
        hydrate_play_events(ctx + stall_u32(g_base + ADDR_CONTEXT_PLAY_EVENTS_OFFSET));
}
