// SPDX-License-Identifier: GPL-3.0-or-later
//
// No Bail, first step: the physics state selector never picks WipeoutGround (300), the skater keeps its current state.
// ReSkate: Extension/Skater/no_bail.cpp `choose_state`. notes/re/skater_no_bail.md

#include "core/common.h"
#include "features/skater/no_bail.h"
#include "features/skater/dark_pop.h"
#include "features/skater/first_person.h"
#include "features/skater/skater_api.h"

enum { kWipeoutGround = 300 };

// The two doubles carry the selector's xmm0/xmm1 inputs through the hook unchanged.
typedef uint32_t (*choose_fn)(uint64_t selector, uint32_t current, double x0, double x1);

static Detour g_detour;
static volatile int g_hooked;
static volatile uint64_t g_filtered;

static uint32_t choose_hook(uint64_t selector, uint32_t current, double x0, double x1) {
    rs_dark_pop_before(selector, current);
    if (cfg_enabled("no_bail") || rs_noclip_flying())
        rs_no_bail_clear_requests(selector, current);
    uint32_t next = rs_dark_pop_after(selector, current, ((choose_fn)g_detour.StubPtr)(selector, current, x0, x1));
    // ponytail: every selector, not only the local skater's (ReSkate checks the owner); fine offline, add the check with multiplayer
    // Only 300 is held, as ReSkate: a 504 refused from the air kept the skater in state 200 on the ground (jumps, landings and slams broke, 2026-10-27);
    // the falls are stopped upstream, by the requests and the cause collector cleared around the physics step.
    if (next == kWipeoutGround && (cfg_enabled("no_bail") || rs_noclip_flying())) { // ReSkate: flight holds No Bail
        if (__sync_add_and_fetch(&g_filtered, 1) <= 5)
            rs_log("OrbiSkate: [+%lu ms] no_bail: wipeout refused, selector 0x%lx stays in state %u", elapsed_ms(),
                   (unsigned long)selector, (unsigned)current);
        rs_score_hud_note_state(current);
        rs_first_person_note_state(current);
        rs_revert_boost_note_state(selector, current);
        return current;
    }
    // A fall in the air or on landing (200/201 -> 504) without the player's dismount: the landing of a good run (100); from the air, the landing state.
    if (next == 504 && ((current >= 200 && current <= 201) || (current >= 400 && current < 500)) && cfg_enabled("no_bail") &&
        !rs_no_bail_dismounting(selector)) {
        uint32_t held = current == 201 ? 100 : current >= 400 ? current : 201; // a hard impact from the air lands (201) instead of staying in 200 inside the ground (fall from the sky, 2026-10-27)
        rs_log("OrbiSkate: [+%lu ms] no_bail: fall %u -> 504 held as %u", elapsed_ms(), (unsigned)current, (unsigned)held);
        rs_score_hud_note_state(held);
        rs_first_person_note_state(held);
        rs_revert_boost_note_state(selector, held);
        return held;
    }
    {   // ponytail: every state change while No Bail or Return after a bail is on, to see what a fall off the board is (user reports 2026-10-27,
        // 2026-10-31); drop once both hold
        static uint32_t s_last;
        static unsigned s_logged;
        if (next != s_last && (cfg_enabled("no_bail") || cfg_enabled("return_after_bail") || cfg_enabled("speed_hud")) && s_logged++ < 250)
            rs_log("OrbiSkate: [+%lu ms] no_bail: state %u -> %u (current %u), selector 0x%lx", elapsed_ms(), (unsigned)s_last, (unsigned)next,
                   (unsigned)current, (unsigned long)selector);
        s_last = next;
    }
    rs_score_hud_note_state(next);
    rs_first_person_note_state(next);
    rs_revert_boost_note_state(selector, next);
    rs_skater_note_bail(next, next == 504 && rs_no_bail_dismounting(selector));
    return next;
}

void hook_no_bail(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0xc8  (20 bytes, no RIP use)
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xc8, 0x00, 0x00, 0x00};
    install_logging_hook("no_bail_hooks", "choose_physics_state", &g_detour, (void *)choose_hook, displaced,
                         sizeof(displaced), &g_hooked);
}

int rs_no_bail_hooked(void) { return g_hooked; }
unsigned long long rs_no_bail_filtered(void) { return g_filtered; }

// The game's own per-step reset of the cause collector (core+0x428), inlined at IDA 0x86303ee: count at +0xe0 and the cause bytes and
// magnitudes in +0x28..+0xd8. ReSkate resets it at the consumers (animation publish, skeleton response) so no cause reaches the bail
// animation; here at the physics hooks (noclip.c). Game thread. notes/re/skater_no_bail.md
#if defined(ADDR_CORE_CAUSES)
void rs_no_bail_reset_causes(uint64_t core) {
    uint64_t causes, ctx;
    if (!cfg_enabled("no_bail") && !rs_noclip_flying())
        return;
    if (!read_u64(core + ADDR_CORE_CAUSES, &causes) || !read_u64(core + ADDR_CORE_CONTEXT, &ctx) || !causes ||
        !readable(causes, 0xe4, NULL, NULL) || *(const volatile uint64_t *)(causes + 0x20) != ctx)
        return;
    memset((void *)(causes + 0x28), 0, 0xb0);
    *(volatile uint32_t *)(causes + 0xe0) = 0;
    rs_no_bail_clear_context(ctx); // the requests the physics step raised after the selector ran, before the animation publishes them
}
#else
void rs_no_bail_reset_causes(uint64_t core) { (void)core; }
#endif
