// SPDX-License-Identifier: GPL-3.0-or-later
//
// Dark Pop: the pre-0.32.0 dark pop put back through the game's own sink-and-pop state (601), the core of ReSkate's
// Extension/Skater/no_bail.cpp "601 route" (Dark Pop 1.0). A flight is armed once D-pad Left, Down or Right has been
// pressed in it with the board upside down; on its landing tick the selector's two 601 inputs are raised for that one
// decision. In 601 the bail requests and the stay bit are cleared before every decision, so the selector falls through
// to 200: the pop. The pop's first ticks are guarded the same way. notes/re/skater_dark_pop.md
//
// ponytail: only the route; ReSkate's later layers (unpatch + hold, keep speed, launch strength, hold flight, re-aim,
// hide the D-pad, probe) are not ported. Add them when the route is seen working on the console.

#include "core/common.h"
#include "features/skater/dark_pop.h"

#include <orbis/Pad.h>

#if defined(ADDR_CTX_WORD_E)

enum { kAir = 200, kLanding = 201, kWipeout = 300, kOffboard = 504, kRoute = 601, kGuardTicks = 12, kLiveLimit = 180 };
#define DPAD_BITS (ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_DOWN | ORBIS_PAD_BUTTON_RIGHT)
#define DARK_BELOW (-0.3f)
#define UPRIGHT_ABOVE 0.3f

typedef struct { uint16_t word; uint8_t bit; } CtxBit;
static const CtxBit kRouteA = {ADDR_CTX_WORD_C, 63}, kRouteB = {ADDR_CTX_WORD_E, 2}, kStay = {ADDR_CTX_WORD_E, 1};
// ReSkate's bail package (PC +0x13c4 0x8000, +0x13c8 0x2c000, +0x13cc 0x400, +0x13d4 0x100) and the animation's bail
// request (PC +0x13d4 bit 27), at the PS4 offsets.
static const CtxBit kBail[] = {{ADDR_CTX_WORD_A, 15}, {ADDR_CTX_WORD_A, 46}, {ADDR_CTX_WORD_A, 47}, {ADDR_CTX_WORD_A, 49},
                               {ADDR_CTX_WORD_C, 10}, {ADDR_CTX_WORD_E, 8},  {ADDR_CTX_WORD_E, 27}};

// Game thread only (the selector hook), apart from the menu reading the status.
static int g_airborne, g_armed, g_need_release, g_raised_a, g_raised_b, g_live, g_board_ok;
static unsigned g_live_ticks, g_guard;
static float g_board_up;
static uint64_t g_routes, g_pops, g_selector;

// ponytail: the first selector that arms owns Dark Pop until its pop is over (no local-skater check, as no_bail.c);
// fine offline, add the owner check with multiplayer.
static int busy(void) { return g_armed || g_live || g_guard; }
static int other(uint64_t selector) { return busy() && selector != g_selector; }

// Byte-wide atomics: the packed words are not 4-aligned, and other producers may write the same word.
static volatile uint8_t *bit_byte(uint64_t ctx, CtxBit b) { return (volatile uint8_t *)(ctx + b.word + b.bit / 8); }
static int test_bit(uint64_t ctx, CtxBit b) { return (*bit_byte(ctx, b) >> (b.bit % 8)) & 1; }
static void set_bit(uint64_t ctx, CtxBit b) { __atomic_fetch_or(bit_byte(ctx, b), (uint8_t)(1u << (b.bit % 8)), __ATOMIC_RELAXED); }
static void clear_bit(uint64_t ctx, CtxBit b) { __atomic_fetch_and(bit_byte(ctx, b), (uint8_t)~(1u << (b.bit % 8)), __ATOMIC_RELAXED); }

static void clear_bail(uint64_t ctx) {
    for (size_t i = 0; i < sizeof(kBail) / sizeof(kBail[0]); i++)
        clear_bit(ctx, kBail[i]);
}

// The board's up axis, height part, as rs_board_respawn_upright reads it.
static int board_up(uint64_t selector, float *up) {
    uint64_t wrapper = 0, physics = 0, parts = 0;
    if (!read_u64(selector + ADDR_SELECTOR_BOARD, &wrapper) || !read_u64(wrapper + ADDR_BOARD_PHYSICS, &physics) ||
        !read_u64(physics + ADDR_BOARD_PARTS, &parts) || !readable(parts + ADDR_BOARD_UP_Y, 4, NULL, NULL))
        return 0;
    float v = *(const volatile float *)(parts + ADDR_BOARD_UP_Y);
    if (!(v >= -1.5f && v <= 1.5f)) // NaN fails too
        return 0;
    *up = v;
    return 1;
}

static void reset(void) { g_armed = g_live = 0, g_guard = 0; }

void rs_dark_pop_before(uint64_t selector, uint32_t current) {
    g_raised_a = g_raised_b = 0;
    if (!cfg_enabled("dark_pop")) {
        reset();
        return;
    }
    if (other(selector))
        return;
    uint64_t ctx = *(const volatile uint64_t *)(selector + ADDR_SELECTOR_CONTEXT); // the selector reads it right after
    // One press, one pop: after a routed landing the D-pad has to be let go before a press counts again.
    int dpad = (overlay_pad_raw() & DPAD_BITS) != 0;
    if (!dpad)
        g_need_release = 0;

    if (g_live) {
        if (current == kRoute && ++g_live_ticks <= kLiveLimit) {
            // Nothing of the landing reaches the selector in 601, and its stay bit comes down: it falls through to 200.
            clear_bail(ctx);
            clear_bit(ctx, kStay);
            return;
        }
        rs_log("OrbiSkate: [+%lu ms] dark_pop: let go after %u ticks in 601 (state %u)", elapsed_ms(), g_live_ticks, (unsigned)current);
        g_live = 0;
    }
    if (g_guard) {
        g_guard--;
        clear_bail(ctx);
    }

    int air = current >= kAir && current < kWipeout;
    g_board_ok = air && board_up(selector, &g_board_up);
    if (!air) {
        g_armed = 0;
        return;
    }
    if (g_board_ok && g_armed && g_board_up > UPRIGHT_ABOVE) {
        g_armed = 0;
        rs_log("OrbiSkate: [+%lu ms] dark_pop: disarmed, board turned back over (up %.2f)", elapsed_ms(), (double)g_board_up);
    }
    if (!g_armed && dpad && !g_need_release && g_board_ok && g_board_up < DARK_BELOW) {
        g_armed = 1, g_selector = selector;
        rs_log("OrbiSkate: [+%lu ms] dark_pop: armed in state %u (board up %.2f)", elapsed_ms(), (unsigned)current, (double)g_board_up);
    }
    // The landing tick of an armed flight with the board still dark: the selector's first 201 test goes to 601.
    if (g_armed && current == kLanding && g_board_ok && g_board_up < DARK_BELOW) {
        if (!test_bit(ctx, kRouteA))
            set_bit(ctx, kRouteA), g_raised_a = 1;
        if (!test_bit(ctx, kRouteB))
            set_bit(ctx, kRouteB), g_raised_b = 1;
    }
}

static void route(uint32_t current, const char *how) {
    g_live = 1, g_live_ticks = 0, g_armed = 0, g_need_release = 1;
    g_routes++;
    rs_log("OrbiSkate: [+%lu ms] dark_pop: dark landing #%llu routed to 601 from %u (%s, board up %.2f)", elapsed_ms(),
           (unsigned long long)g_routes, (unsigned)current, how, (double)g_board_up);
}

uint32_t rs_dark_pop_after(uint64_t selector, uint32_t current, uint32_t chosen) {
    if (other(selector))
        return chosen;
    if (g_raised_a || g_raised_b) {
        uint64_t ctx = *(const volatile uint64_t *)(selector + ADDR_SELECTOR_CONTEXT);
        if (g_raised_a)
            clear_bit(ctx, kRouteA);
        if (g_raised_b)
            clear_bit(ctx, kRouteB);
        g_raised_a = g_raised_b = 0;
        if (chosen == kRoute)
            route(current, "landing");
        else
            rs_log("OrbiSkate: [+%lu ms] dark_pop: route bits raised but the selector chose %u", elapsed_ms(), (unsigned)chosen);
    } else if (g_armed && current == kAir && chosen == kOffboard && g_board_ok && g_board_up < DARK_BELOW) {
        // Early dismount: straight from the air to 504 with no landing tick (ReSkate 1.0), sent to 601 instead.
        chosen = kRoute;
        route(current, "early dismount");
    } else if (g_live && current == kRoute && chosen != kRoute) {
        g_live = 0, g_guard = kGuardTicks;
        g_pops++;
        rs_log("OrbiSkate: [+%lu ms] dark_pop: pop #%llu, 601 -> %u after %u ticks", elapsed_ms(), (unsigned long long)g_pops,
               (unsigned)chosen, g_live_ticks);
    }
    // In 601 and through the guard the skater never bails (No Bail's own rule, borrowed).
    if ((g_live || g_guard) && (chosen == kWipeout || chosen == kOffboard))
        chosen = current;
    return chosen;
}

// ReSkate filter_requests, before the selector runs: the explicit bail request (PC +0x13c4 bit 15) and the animation's (+0x13d4 bit 27) go,
// so the native ground / air / walking transitions still run and only a result of 300 has to be held (no_bail.c).
void rs_no_bail_clear_context(uint64_t ctx) {
    if (!ctx || !readable(ctx, 0x2000, NULL, NULL))
        return;
    // The bail package without bit 8 of word E (the player's own dismount): the whole package froze the left stick (user report 2026-10-27)
    // and the two request bits alone left falls (201 -> 504 in the log), so the collision bail words go too.
    // The collision words (A46.., C10) also steer on the ground: cleared only in the air states 200..299, where the falls start (user report: left stick dead).
    for (size_t i = 0; i < sizeof(kBail) / sizeof(kBail[0]); i++) {
        int request = (kBail[i].word == ADDR_CTX_WORD_A && kBail[i].bit == 15) || (kBail[i].word == ADDR_CTX_WORD_E && kBail[i].bit == 27);
        if ((request || g_airborne) && !(kBail[i].word == ADDR_CTX_WORD_E && kBail[i].bit == 8))
            clear_bit(ctx, kBail[i]);
    }
}

// The player's own dismount request (word E bit 8), kept by the clears above: a 504 chosen without it is a fall, not the player stepping off.
int rs_no_bail_dismounting(uint64_t selector) {
    uint64_t ctx = 0;
    return read_u64(selector + ADDR_SELECTOR_CONTEXT, &ctx) && ctx && readable(ctx, 0x2000, NULL, NULL) && test_bit(ctx, (CtxBit){ADDR_CTX_WORD_E, 8});
}

void rs_no_bail_clear_requests(uint64_t selector, uint32_t current) {
    uint64_t ctx = 0;
    g_airborne = (current >= kAir && current < kWipeout) || (current >= 400 && current < 500); // air, and the grinds (400s: the bail from a grind needs the collision words too)
    if (read_u64(selector + ADDR_SELECTOR_CONTEXT, &ctx))
        rs_no_bail_clear_context(ctx);
}

void rs_dark_pop_status(RsDarkPopStatus *out) {
    out->armed = g_armed, out->board_ok = g_board_ok, out->board_up = g_board_up;
    out->routes = g_routes, out->pops = g_pops;
}

#else
void rs_dark_pop_before(uint64_t selector, uint32_t current) { (void)selector, (void)current; }
uint32_t rs_dark_pop_after(uint64_t selector, uint32_t current, uint32_t chosen) { return (void)selector, (void)current, chosen; }
void rs_dark_pop_status(RsDarkPopStatus *out) { memset(out, 0, sizeof(*out)); }
void rs_no_bail_clear_requests(uint64_t selector, uint32_t current) { (void)selector, (void)current; }
void rs_no_bail_clear_context(uint64_t ctx) { (void)ctx; }
int rs_no_bail_dismounting(uint64_t selector) { return (void)selector, 0; }
#endif
