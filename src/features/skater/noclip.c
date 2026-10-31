// SPDX-License-Identifier: GPL-3.0-or-later
//
// Noclip: flight off the board (the skater's bodies) and riding (the board's and the skater's, as ReSkate).
// ReSkate: Extension/Skater/client_noclip.cpp (noclip_apply_velocity), offboard_flight.cpp (sync_offboard_flight_velocity),
// client_debug.cpp (debug_flight_tick) and free_flight.h (controller_flight_input, flight_velocity). notes/re/skater_noclip.md
//
// Client tick (game thread): while armed, the flight velocity is built from the view the game shows (view manager pose, as the
// freecam reads it) and the pad: left stick along the view, R2 / L2 up / down, L3 x4. It is valid 250 ms, as ReSkate's request.
// One hook, physics_update(core) (core vtable slot +0x50), which runs the active movement controller [core+0x3b0].
// PS4: skater_motion is inlined in every off-board substate update, but each one ends by calling its tail (skater_motion_apply,
// rig only). That hook does ReSkate's noclip_motion_target: target translation = skater root + flight velocity * dt (the native
// spring cannot stretch, no stored energy on release), whatever the substate (ground, slide, falling, the two others, ragdolls),
// and syncs the active substate's velocity. After the update, the skeleton (and, riding, the board) bodies get the velocity.
// Disarmed (no fresh flight velocity, no boost pending), the hook only counts the call and forwards.

#include "core/common.h"
#include "features/skater/noclip.h"
#include "features/skater/freecam.h"
#include "features/skater/no_bail.h"
#include "features/multiplayer/remote_collision.h"
#include <math.h>

#if defined(ADDR_OFFBOARD_VTABLE)

#include <orbis/Pad.h>

#define FLIGHT_VALID_US 250000u

typedef void (*core_fn)(uint64_t core);

static Detour g_pre_detour, g_post_detour;
static volatile int g_post_hooked, g_motion_hooked;
static volatile uint64_t g_motion_overrides;
static volatile int g_hooked, g_layout_ok, g_armed;
static volatile float g_speed = 20.0f;
static volatile float g_vel[3];
static volatile uint64_t g_vel_until;
static volatile float g_boost_forward, g_boost_up;
static volatile int g_boost_pending;
static volatile uint64_t g_calls, g_steps, g_core;
static volatile uint64_t g_core_seen_ms;
static volatile uint32_t g_substate;
static const char *volatile g_reason = "hooks not installed";
static int g_alt_valid;
static float g_alt;

typedef struct {
    uint64_t core, ctx, parent, rig, parts, board_parts; // board_parts: 0 when the board's layout did not check out
    float dt;
} Flight;

static uint64_t u64_at(uint64_t a) { return *(const volatile uint64_t *)a; }

static int finite3(const float *v, float limit) {
    for (int i = 0; i < 3; i++)
        if (!(v[i] == v[i]) || v[i] > limit || v[i] < -limit)
            return 0;
    return 1;
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

// ReSkate debug_noclip_bodies + sync_offboard_flight_velocity ownership checks, on the PS4 layout. 0 (reason set) if any link differs.
static int resolve(uint64_t core, Flight *f) {
    uint64_t ctx, board, rig, parent, phys, parts;
    if (!readable(core, ADDR_CORE_RIG + 8, NULL, NULL) || (u64_at(core) != g_base + ADDR_SKATER_CORE_VTABLE && u64_at(core) != g_base + ADDR_SKATER_CORE_DERIVED_VTABLE))
        return g_reason = "not the skater core", 0;
    ctx = u64_at(core + ADDR_CORE_CONTEXT), board = u64_at(core + ADDR_CORE_BOARD), rig = u64_at(core + ADDR_CORE_RIG);
    parent = u64_at(core + ADDR_CORE_OFFBOARD);
    if (!ctx || !board || !rig || !readable(parent, ADDR_OFFBOARD_FALLING + 0x20, NULL, NULL) ||
        u64_at(parent) != g_base + ADDR_OFFBOARD_VTABLE || u64_at(parent + ADDR_OFFBOARD_CONTEXT) != ctx ||
        u64_at(parent + ADDR_OFFBOARD_BOARD) != board || u64_at(parent + ADDR_OFFBOARD_RIG) != rig)
        return g_reason = "off-board owner changed", 0;
    if (!readable(rig, ADDR_RIG_TARGET + 0x40, NULL, NULL) || u64_at(rig + ADDR_RIG_CORE) != core)
        return g_reason = "skater motion ownership changed", 0;
    phys = u64_at(rig + ADDR_RIG_PHYSICS);
    if (!readable(phys, ADDR_PHYSICS_BODIES + 8, NULL, NULL) || u64_at(phys) != g_base + ADDR_SKELETON_PHYSICS_VTABLE)
        return g_reason = "unsupported skeleton physics", 0;
    parts = u64_at(phys + ADDR_PHYSICS_BODIES);
    if (!readable(parts, ADDR_RIG_BODY_COUNT * ADDR_BODY_SIZE, NULL, NULL) ||
        *(const volatile uint32_t *)parts != ADDR_RIG_BODY_COUNT)
        return g_reason = "unsupported body layout", 0;
    for (uint32_t i = 1; i <= ADDR_RIG_FLIGHT_BODIES; i++)
        if (u64_at(parts + i * ADDR_BODY_SIZE + ADDR_BODY_OWNER) != phys)
            return g_reason = "body ownership changed", 0;
    if (!readable(ctx + ADDR_CTX_DT, 4, NULL, NULL))
        return g_reason = "no context", 0;
    f->dt = *(const volatile float *)(ctx + ADDR_CTX_DT);
    if (!(f->dt >= 0.0f && f->dt <= 0.1f))
        return g_reason = "invalid timestep", 0;
    f->core = core, f->ctx = ctx, f->parent = parent, f->rig = rig, f->parts = parts;
    // The board's bodies (riding): board physics owns all 9, as the skeleton's own its 26.
    f->board_parts = 0;
    uint64_t bphys = readable(board + ADDR_HOLDER_BOARD_PHYSICS, 8, NULL, NULL) ? u64_at(board + ADDR_HOLDER_BOARD_PHYSICS) : 0;
    uint64_t bparts = bphys && readable(bphys + ADDR_PHYSICS_BODIES, 8, NULL, NULL) ? u64_at(bphys + ADDR_PHYSICS_BODIES) : 0;
    if (bparts && readable(bparts, ADDR_BOARD_BODY_COUNT * ADDR_BODY_SIZE, NULL, NULL) &&
        *(const volatile uint32_t *)bparts == ADDR_BOARD_BODY_COUNT) {
        f->board_parts = bparts;
        for (uint32_t i = 0; i < ADDR_BOARD_BODY_COUNT; i++)
            if (u64_at(bparts + i * ADDR_BODY_SIZE + ADDR_BODY_OWNER) != bphys)
                f->board_parts = 0;
        static int logged;
        if (!logged && (logged = 1))
            rs_log("OrbiSkate: noclip: board physics 0x%lx (vtable +0x%lx) bodies 0x%lx: %s", (unsigned long)bphys,
                   (unsigned long)(u64_at(bphys) - g_base), (unsigned long)bparts, f->board_parts ? "9 owned bodies" : "owner MISMATCH");
    }
    return 1;
}

static int offboard(const Flight *f) { return u64_at(f->core + ADDR_CORE_MOVEMENT) == f->parent; }

// Velocity of the active FollowGround / FollowGroundSlide / Falling substate, or 0 (animation, trajectory, ragdoll: ReSkate
// leaves those alone too). Sets g_substate for the menu.
static float *substate_velocity(const Flight *f) {
    static const uint64_t offsets[3] = {ADDR_OFFBOARD_GROUND, ADDR_OFFBOARD_SLIDE, ADDR_OFFBOARD_FALLING};
    static const uint64_t vtables[3] = {ADDR_FOLLOW_GROUND_VTABLE, ADDR_FOLLOW_GROUND_SLIDE_VTABLE, ADDR_FALLING_VTABLE};
    uint64_t active = u64_at(f->parent + ADDR_OFFBOARD_ACTIVE);
    for (int i = 0; i < 3; i++) {
        if (active != f->parent + offsets[i])
            continue;
        if (u64_at(active) != g_base + vtables[i])
            break;
        g_substate = (uint32_t)i + 1;
        return (float *)(active + ADDR_SUBSTATE_VELOCITY);
    }
    // 5 / 6: the two other embedded substates (their velocity layout is not checked: target override and bodies only), 4: other
    g_substate = active == f->parent + ADDR_OFFBOARD_STATE_310 && u64_at(active) == g_base + ADDR_OFFBOARD_STATE_310_VTABLE   ? 5
                 : active == f->parent + ADDR_OFFBOARD_STATE_460 && u64_at(active) == g_base + ADDR_OFFBOARD_STATE_460_VTABLE ? 6
                                                                                                                              : 4;
    return 0;
}

// The skater root as the Falling substate reads it for its own target (ReSkate: the entity position). 0 if not finite.
static int root_position(const Flight *f, float out[3]) {
    uint32_t flags = *(const volatile uint32_t *)(f->ctx + ADDR_CTX_ROOT_FLAGS);
    const volatile float *p = (const volatile float *)(f->ctx + ((flags & 1u) ? ADDR_CTX_ROOT_LIVE : ADDR_CTX_ROOT_CACHED));
    out[0] = p[0], out[1] = p[1], out[2] = p[2];
    return finite3(out, 1000000.0f);
}

// The velocity noclip_tick published, if still fresh. 0 when disarmed or stale (ticks stopped, view lost).
static int flight_input(float v[3]) {
    if (!g_armed || sceKernelGetProcessTime() >= g_vel_until)
        return 0;
    v[0] = g_vel[0], v[1] = g_vel[1], v[2] = g_vel[2];
    return finite3(v, 6000.0f);
}

static void write_bodies(const Flight *f, const float v[3], int add) {
    for (uint32_t i = 1; i <= ADDR_RIG_FLIGHT_BODIES; i++) {
        uint64_t body = f->parts + i * ADDR_BODY_SIZE;
        volatile float *vel = (volatile float *)(body + ADDR_BODY_VELOCITY);
        float w[3] = {v[0], v[1], v[2]};
        if (add) // boost: horizontal kick added, upward speed at least v[1]
            w[0] += vel[0], w[1] = (v[1] > 0.0f && vel[1] < v[1]) ? v[1] : vel[1], w[2] += vel[2];
        if (!finite3(w, 100000.0f))
            continue;
        vel[0] = w[0], vel[1] = w[1], vel[2] = w[2]; // fourth lane kept
        *(volatile uint32_t *)(body + ADDR_BODY_FLAGS) |= 8u; // native "velocity changed" bit
    }
}

// ReSkate off-board boost, reduced: adds the kick to the substate velocity and the skeleton bodies once (up = at least that speed).
static void apply_boost(const Flight *f) {
    const float *m = (const float *)(f->rig + ADDR_RIG_TARGET);
    float flat = sqrtf(m[8] * m[8] + m[10] * m[10]);
    float add[3] = {0.0f, g_boost_up, 0.0f};
    float *sv = substate_velocity(f);
    g_boost_pending = 0;
    if (flat > 0.1f && flat < 10.0f)
        add[0] = m[8] / flat * g_boost_forward, add[2] = m[10] / flat * g_boost_forward;
    if (sv && finite3(sv, 100000.0f)) {
        sv[0] += add[0], sv[2] += add[2];
        if (add[1] > 0.0f && sv[1] < add[1])
            sv[1] = add[1];
    }
    write_bodies(f, add, 1);
    rs_log("OrbiSkate: [+%lu ms] noclip: boost forward %.1f up %.1f (core 0x%lx, substate %u)", elapsed_ms(),
           (double)g_boost_forward, (double)g_boost_up, (unsigned long)f->core, (unsigned)g_substate);
}

// Picks the skater the flight follows: the first verified core, again after it has not been seen for a second (respawn).
// ponytail: every skater core qualifies, not only the local one (ReSkate checks the player binding); fine offline, add the check with multiplayer
static int owns(uint64_t core) {
    uint64_t now = elapsed_ms();
    if (g_core && g_core != core && now - g_core_seen_ms < 1000)
        return 0;
    if (g_core != core)
        g_alt_valid = 0, g_core = core;
    g_core_seen_ms = now;
    return 1;
}

// ReSkate noclip_apply_velocity while riding: altitude hold on the board's root body, then the flight velocity in the 9 board
// bodies and skeleton bodies 1..23, after the update.
static int g_alt_riding;
static void ride(const Flight *f, const float in[3]) {
    float height = *(const volatile float *)(f->board_parts + ADDR_BODY_HEIGHT), v[3] = {in[0], in[1], in[2]};
    if (!(height == height) || height > 1000000.0f || height < -1000000.0f) {
        g_reason = "invalid board altitude";
        return;
    }
    if (!g_alt_valid || !g_alt_riding)
        g_alt = height, g_alt_valid = 1, g_alt_riding = 1;
    g_alt = clampf(g_alt, height - 3.0f, height + 3.0f);
    v[1] += clampf((g_alt - height) * 12.0f, -8.0f, 8.0f);
    g_alt += in[1] * f->dt;
    if (!finite3(v, 6000.0f))
        return;
    for (uint32_t i = 0; i < ADDR_BOARD_BODY_COUNT; i++) {
        uint64_t body = f->board_parts + i * ADDR_BODY_SIZE;
        volatile float *vel = (volatile float *)(body + ADDR_BODY_VELOCITY);
        vel[0] = v[0], vel[1] = v[1], vel[2] = v[2];
        *(volatile uint32_t *)(body + ADDR_BODY_FLAGS) |= 8u;
    }
    write_bodies(f, v, 0);
    if (__sync_add_and_fetch(&g_steps, 1) == 1)
        rs_log("OrbiSkate: [+%lu ms] noclip: first flight step (riding), core 0x%lx v=(%.1f, %.1f, %.1f)", elapsed_ms(), (unsigned long)f->core,
               (double)v[0], (double)v[1], (double)v[2]);
    g_reason = "flying (on the board)";
}

// ---- Revert Boost (cfg revert_boost) ----------------------------------------------------------------------------------------
// ReSkate client_noclip.cpp trainer_revert_boost + no_bail.cpp track_spin. When the game auto reverts a landing the board is still
// well out of line with the body and the game swings it round; earlier builds gained speed there, this gives it back. Measuring,
// thresholds and sizes are AutoRevertBoost's (Sivaes, jaq and OVM, github.com/Sivaes/AutoRevertBoost, GPL-3.0), ReSkate's
// RevertTuning defaults. The turn is measured every physics step in the pre hook, right after the state choice (ReSkate: in the
// selector); the landing is judged in the post hook of the same step (ReSkate: after the physics update) and the boost scales the
// XZ velocity of the bodies noclip's riding flight writes (board 0..8, skeleton 1..23), dirty bit 8 as the native writers.
// ponytail: ReSkate's slip rule (off as shipped, min_slip 90), strength and tuning sliders are not ported: fixed defaults.
#define RV_MIN_SPIN 90.0f    // degrees the skater must have turned in the air
#define RV_MIN_TWIST 40.0f   // degrees the board must land out of line with the body
#define RV_BEND_BOOST 2.0f   // m/s for a board turned 40 degrees past the body, rising to
#define RV_FULL_BOOST 4.0f   // m/s at 360 degrees (2.6 at 140)
#define RV_AUTO_BOOST 1.5f   // m/s past 140 degrees: an auto revert
#define RV_MAX_SPEED 40.0f   // m/s: nothing is added above this
#define RV_COOLDOWN_MS 500u
#define RV_MIN_AIR_MS 250u
#define RV_PI 3.14159265f

static volatile uint64_t g_rv_ctx; // context and state of the last choice, from the No Bail selector hook (same thread)
static volatile uint32_t g_rv_state;

// Physics thread only (the selector, pre and post hooks of one core update).
static struct {
    int airborne, have_yaw, board_ok, landed, board_valid;
    float yaw, spin, board_yaw, board_spin;
    uint64_t took_off, cooldown_until, air_ms, core;
    float spin_deg, board_spin_deg, offset_deg; // the landing, judged in the post hook of the same step
    uint32_t last_air, to;
    Flight f;
} g_rv;

void rs_revert_boost_note_state(uint64_t selector, uint32_t chosen) {
#if defined(ADDR_SELECTOR_CONTEXT)
    g_rv_ctx = *(const volatile uint64_t *)(selector + ADDR_SELECTOR_CONTEXT); // the selector itself read it this call
    g_rv_state = chosen;
#else
    (void)selector, (void)chosen;
#endif
}

static float wrap_pi(float d) {
    while (d > RV_PI)
        d -= 2 * RV_PI;
    while (d < -RV_PI)
        d += 2 * RV_PI;
    return d;
}

// The deck's heading from board body 0's rotation rows, as ReSkate (rows unit length, forward not vertical). NaN fails.
static int board_heading(uint64_t parts, float *yaw) {
    const volatile float *b = (const volatile float *)(parts + ADDR_BODY_TRANSFORM);
    for (int r = 0; r < 3; r++)
        if (!(fabsf(b[r * 4] * b[r * 4] + b[r * 4 + 1] * b[r * 4 + 1] + b[r * 4 + 2] * b[r * 4 + 2] - 1.0f) < 0.05f))
            return 0;
    if (!(fabsf(b[8]) + fabsf(b[10]) > 1e-3f))
        return 0;
    *yaw = atan2f(b[8], b[10]);
    return 1;
}

static void revert_watch(uint64_t core) {
    Flight f;
    uint64_t ctx = 0, now = elapsed_ms();
    float yaw, board_yaw = 0.0f;
    g_rv.landed = 0;
    if (!cfg_enabled("revert_boost")) {
        g_rv.airborne = g_rv.have_yaw = 0;
        return;
    }
    if (!read_u64(core + ADDR_CORE_CONTEXT, &ctx) || !ctx || ctx != g_rv_ctx)
        return; // not the core whose selector just ran
    const char *keep = g_reason; // resolve() writes noclip's status
    int ok = resolve(core, &f);
    g_reason = keep;
    if (!ok || !f.board_parts) {
        g_rv.airborne = g_rv.have_yaw = 0;
        return;
    }
    // The skater's heading: the entity's world matrix, as ReSkate (watch_revert_spin: transform collection [E+0x70], back pointer,
    // matrix at +0x10 + (first + 2 * extra) * 0x20, forward row +0x20; the layout population.c and pose_sync already read).
    // The rig target's forward row read first gave a body that turned with the board: every landing was "in line" (console 2026-10-31).
    uint64_t e = pose_sync_local_entity(), coll = 0, back = 0, mtx = 0;
    if (e && read_u64(e + 0x70, &coll) && coll && read_u64(coll, &back) && back == e)
        mtx = coll + 0x10 + ((uint64_t)*(const volatile uint8_t *)(coll + 9) + 2 * (uint64_t)*(const volatile uint8_t *)(coll + 0xa)) * 0x20;
    if (!mtx || !readable(mtx, 0x40, NULL, NULL)) {
        g_rv.airborne = g_rv.have_yaw = 0;
        return;
    }
    const volatile float *m = (const volatile float *)mtx;
    float m8 = m[8], m10 = m[10], flat = fabsf(m8) + fabsf(m10);
    if (!(flat > 1e-3f && flat < 10.0f)) {
        g_rv.airborne = g_rv.have_yaw = 0;
        return;
    }
    yaw = atan2f(m8, m10);
    int board_ok = board_heading(f.board_parts, &board_yaw);
    uint32_t chosen = g_rv_state;
    // ReSkate: air is 200..299; on PS4 the 4xx states are in the air too (no_bail.c holds them as such).
    int air = (chosen >= 200 && chosen < 300) || (chosen >= 400 && chosen < 500);
    if (!g_rv.airborne) {
        if (air && g_rv.have_yaw) { // counted from the last ground pose, so the turn begun on the takeoff step is kept
            g_rv.airborne = 1;
            g_rv.spin = wrap_pi(yaw - g_rv.yaw);
            g_rv.board_spin = board_ok && g_rv.board_ok ? wrap_pi(board_yaw - g_rv.board_yaw) : 0.0f;
            g_rv.board_ok = board_ok && g_rv.board_ok;
            g_rv.took_off = now, g_rv.last_air = chosen;
        }
    } else {
        g_rv.spin += wrap_pi(yaw - g_rv.yaw);
        if (g_rv.board_ok && board_ok)
            g_rv.board_spin += wrap_pi(board_yaw - g_rv.board_yaw);
        else
            g_rv.board_ok = 0;
        if (air)
            g_rv.last_air = chosen;
        else { // the pose read here is the one the flight ended with, before the game's revert turns it
            g_rv.landed = 1, g_rv.airborne = 0;
            g_rv.spin_deg = g_rv.spin * 180.0f / RV_PI;
            g_rv.board_spin_deg = g_rv.board_spin * 180.0f / RV_PI;
            g_rv.offset_deg = wrap_pi(board_yaw - yaw) * 180.0f / RV_PI;
            g_rv.board_valid = g_rv.board_ok;
            g_rv.to = chosen, g_rv.air_ms = now - g_rv.took_off;
            g_rv.core = core, g_rv.f = f;
        }
    }
    g_rv.yaw = yaw, g_rv.have_yaw = 1;
    if (!g_rv.airborne)
        g_rv.board_ok = board_ok; // on the ground: whether the next takeoff has a board pose
    g_rv.board_yaw = board_yaw;
}

static void scale_xz(uint64_t parts, uint32_t first, uint32_t last, float s) {
    for (uint32_t i = first; i <= last; i++) {
        uint64_t body = parts + i * ADDR_BODY_SIZE;
        volatile float *vel = (volatile float *)(body + ADDR_BODY_VELOCITY);
        float x = vel[0] * s, z = vel[2] * s;
        if (!(fabsf(x) < 100000.0f && fabsf(z) < 100000.0f))
            continue;
        vel[0] = x, vel[2] = z;
        *(volatile uint32_t *)(body + ADDR_BODY_FLAGS) |= 8u;
    }
}

static void revert_judge(uint64_t core) {
    if (!g_rv.landed || g_rv.core != core)
        return;
    g_rv.landed = 0;
    const Flight *f = &g_rv.f;
    const volatile float *v0 = (const volatile float *)(f->board_parts + ADDR_BODY_VELOCITY);
    float offset = fmodf(fabsf(g_rv.offset_deg), 180.0f), spin = fabsf(g_rv.spin_deg);
    float rotation = g_rv.board_valid ? fabsf(g_rv.board_spin_deg - g_rv.spin_deg) : 0.0f;
    float speed = sqrtf(v0[0] * v0[0] + v0[2] * v0[2]);
    offset = fminf(offset, 180.0f - offset); // 0: lined up, forward or fakie
    int twisted = g_rv.board_valid && offset >= RV_MIN_TWIST;
    // ReSkate revert_boost_amount: a bend (to 140 degrees) +2 m/s at 40 rising to +2.6 at 140; an auto revert a flat +1.5.
    float amount = rotation > 140.0f ? RV_AUTO_BOOST
                                     : RV_BEND_BOOST + (RV_FULL_BOOST - RV_BEND_BOOST) * clampf((rotation - 40.0f) / 320.0f, 0.0f, 1.0f);
    if (!twisted)
        amount = fminf(amount, RV_AUTO_BOOST);
    float added = speed < 100000.0f ? fminf(amount, RV_MAX_SPEED - speed) : 0.0f; // NaN: 0
    uint64_t now = elapsed_ms();
    const char *outcome = spin < RV_MIN_SPIN                         ? "no boost: not enough spin"
                          : !twisted                                 ? "no boost: the board landed in line with the body (a clean landing)"
                          : g_rv.to < 100 || g_rv.to >= 200 || offboard(f) ? "no boost: not riding"
                          : g_rv.air_ms < RV_MIN_AIR_MS              ? "no boost: too short a flight"
                          : now < g_rv.cooldown_until                ? "no boost: too soon after the last"
                          : !(speed >= 1.0f) || !(added > 0.005f)    ? "no boost: standing still or already at the speed limit"
                                                                     : "boost";
    int fire = outcome[0] == 'b';
    static unsigned s_logged;
    if (s_logged++ < 200)
        rs_log("OrbiSkate: [+%lu ms] revert_boost: %s (spin %.0f, board offset %.0f, board rotation %.0f%s, speed %.1f, added %.2f, "
               "air %lu ms, %u -> %u)",
               elapsed_ms(), outcome, (double)spin, (double)offset, (double)rotation, g_rv.board_valid ? "" : " unread", (double)speed,
               (double)(fire ? added : 0.0f), (unsigned long)g_rv.air_ms, (unsigned)g_rv.last_air, (unsigned)g_rv.to);
    if (!fire)
        return;
    float scale = (speed + added) / speed;
    scale_xz(f->board_parts, 0, ADDR_BOARD_BODY_COUNT - 1, scale);
    scale_xz(f->parts, 1, ADDR_RIG_FLIGHT_BODIES, scale);
    g_rv.cooldown_until = now + RV_COOLDOWN_MS;
}

static void flight_after(const Flight *fp, const float in[3], int flying, int active, int riding);

// What the step before the movement update decided, for the step after it (same core, same tick; game thread only).
static struct {
    uint64_t core;
    Flight f;
    float in[3];
    int flying, active, riding;
} g_step;

// Before the movement update: the derived core's update runs the choose-state step (this hook), then [core+0x3b0]'s update.
static void physics_pre_hook(uint64_t core) {
    Flight f;
    float in[3] = {0, 0, 0};
    int flying = 0, active = 0, riding = 0;
    rs_no_bail_reset_causes(core);
    ((core_fn)g_pre_detour.StubPtr)(core); // the state the update will run is chosen here
    g_step.core = 0;
    __sync_add_and_fetch(&g_calls, 1);
    revert_watch(core);
    if (g_armed || g_boost_pending) {
        flying = flight_input(in);
        if ((flying || g_boost_pending) && resolve(core, &f) && owns(core)) {
            active = offboard(&f);
            if (!active && flying && !f.board_parts)
                g_reason = "riding: board layout unknown, hop off the board", g_alt_valid = 0;
            riding = !active && flying && f.board_parts && f.dt > 0.0f;
            if (!active && g_boost_pending) // ReSkate: velocity boosts off the board need walking, falling or gliding
                g_boost_pending = 0, g_reason = "boost refused: on the board";
        }
    }

    if (!active && !riding)
        return;
    g_step.f = f, g_step.flying = flying, g_step.active = active, g_step.riding = riding;
    g_step.in[0] = in[0], g_step.in[1] = in[1], g_step.in[2] = in[2];
    g_step.core = core;
}

// After the movement update (the call that follows it in the core's update): ReSkate's post-update writes.
static void physics_post_hook(uint64_t core) {
    rs_no_bail_reset_causes(core); // before the animation publishes the causes
    rs_core_ghost(core, g_step.core == core && g_step.flying); // flight passes through the world
    if (g_step.core == core) {
        g_step.core = 0;
        flight_after(&g_step.f, g_step.in, g_step.flying, g_step.active, g_step.riding);
    }
    revert_judge(core);
    ((core_fn)g_post_detour.StubPtr)(core);
}

// ReSkate noclip_skater_motion / noclip_motion_target, on the tail every off-board substate calls with the target it wrote at
// rig+0x4720: inside the movement update, so g_step holds this tick's flight. Root + velocity * dt replaces the translation (the
// inverse row is rebuilt from the rotation the substate wrote), then the active substate's velocity is synced to the request.
// The Detour library cannot length-decode the VEX instructions that open the tail (install failed in the log of 2026-10-27), so the hook
// is built by hand: motion_orig runs the 19 displaced bytes (no RIP use) and jumps back into the game 19 bytes in; the site gets
// `jmp [rip+0]; hook`. The tail's first 19 bytes are three whole instructions with no branch target inside (notes/re/skater_noclip.md).
__attribute__((visibility("hidden"))) uint64_t rs_motion_resume;
__attribute__((naked)) static uint64_t motion_orig(uint64_t rig) {
    __asm__ volatile(".byte 0x48,0x8b,0x07\n"
                     ".byte 0xc5,0xf8,0x10,0x87,0x50,0x47,0x00,0x00\n"
                     ".byte 0xc5,0xf8,0x5c,0x87,0x70,0x58,0x00,0x00\n"
                     "jmp *rs_motion_resume(%rip)\n");
}

static uint64_t motion_apply_hook(uint64_t rig) {
    if (g_step.core && g_step.active && g_step.flying && g_step.f.dt > 0.0f && rig == g_step.f.rig && offboard(&g_step.f)) {
        const Flight *f = &g_step.f;
        volatile float *t = (volatile float *)(rig + ADDR_RIG_TARGET + 0x30), *inv = (volatile float *)(rig + ADDR_RIG_TARGET_INVERSE);
        const volatile float *last = (const volatile float *)(rig + ADDR_RIG_LAST_TARGET);
        float root[3], n[3], *sv;
        int ok = root_position(f, root);
        // ponytail: the root offset choice (context +0x7c0 / +0x8e0) is read from Falling only; a root over 3 m from the last applied
        // target is taken as wrong and the last target anchors instead (one-step stretch kept), until the console log confirms the root
        for (int i = 0; ok && i < 3; i++)
            if (root[i] - last[i] > 3.0f || last[i] - root[i] > 3.0f)
                root[0] = last[0], root[1] = last[1], root[2] = last[2], ok = 2;
        for (int i = 0; ok && i < 3; i++)
            n[i] = root[i] + g_step.in[i] * f->dt;
        if (ok && finite3(n, 1000000.0f)) {
            t[0] = n[0], t[1] = n[1], t[2] = n[2]; // w kept
            for (int j = 0; j < 4; j++)
                inv[12 + j] = -(n[0] * inv[j] + n[1] * inv[4 + j] + n[2] * inv[8 + j]);
            if ((sv = substate_velocity(f)) != 0 && finite3(sv, 100000.0f)) // ReSkate sync_offboard_flight_velocity
                sv[0] = g_step.in[0], sv[1] = g_step.in[1], sv[2] = g_step.in[2];
            if (__sync_add_and_fetch(&g_motion_overrides, 1) == 1 || ok == 2) {
                static uint64_t s_far_ms;
                if (ok != 2 || elapsed_ms() - s_far_ms >= 1000)
                    s_far_ms = elapsed_ms(),
                    rs_log("OrbiSkate: noclip: motion target %s: root (%.2f %.2f %.2f) last target (%.2f %.2f %.2f) substate %u",
                           ok == 2 ? "anchored on the LAST TARGET (root over 3 m away)" : "overridden", (double)root[0], (double)root[1],
                           (double)root[2], (double)last[0], (double)last[1], (double)last[2], (unsigned)g_substate);
            }
        } else
            g_reason = "invalid skater root: target left native";
    }
    return motion_orig(rig);
}

static void flight_after(const Flight *fp, const float in[3], int flying, int active, int riding) {
    Flight f = *fp;
    float v[3], *sv;
    if (riding) {
        ride(&f, in);
        return;
    }
    if (!active)
        return;
    if (!offboard(&f)) { // the update itself left the off-board state
        g_alt_valid = 0;
        return;
    }
    if (g_boost_pending)
        apply_boost(&f);
    if (!flying)
        return;
    if (!(f.dt > 0.0f)) {
        g_alt_valid = 0;
        return;
    }
    // ReSkate noclip_apply_velocity: altitude hold against gravity drift, then XYZ at +0x70 and dirty bit 8 at +0x60 of
    // each skeleton velocity body (1..23), after the movement-state update.
    float root[3];
    {
        float height;
        if (!root_position(&f, root)) {
            g_reason = "invalid flight altitude";
            return;
        }
        height = root[1];
        v[0] = in[0], v[1] = in[1], v[2] = in[2];
        if (!g_alt_valid || g_alt_riding)
            g_alt = height, g_alt_valid = 1, g_alt_riding = 0;
        g_alt = clampf(g_alt, height - 3.0f, height + 3.0f);
        v[1] += clampf((g_alt - height) * 12.0f, -8.0f, 8.0f);
        g_alt += in[1] * f.dt;
    }
    if (!finite3(v, 6000.0f))
        return;
    if ((sv = substate_velocity(&f)) != 0 && finite3(sv, 100000.0f) && !g_motion_hooked) // the motion hook syncs it otherwise
        sv[0] = v[0], sv[1] = v[1], sv[2] = v[2];
    write_bodies(&f, v, 0);
    {   // ponytail: where the skater goes against what was asked, while the flight is wrong on console (user report 2026-10-27); drop once fixed
        static uint64_t s_pos_ms;
        uint64_t now = elapsed_ms();
        if (now - s_pos_ms >= 250) {
            const float *t = (const float *)(f.rig + ADDR_RIG_TARGET + 0x30), *b = (const float *)(f.parts + ADDR_BODY_SIZE + 0x50);
            s_pos_ms = now;
            rs_log("OrbiSkate: noclip: step v (%.1f %.1f %.1f) dt %.4f substate %u target (%.2f %.2f %.2f) root (%.2f %.2f %.2f) body1 "
                   "(%.2f %.2f %.2f) motion overrides %lu",
                   (double)v[0], (double)v[1], (double)v[2], (double)f.dt, (unsigned)g_substate, (double)t[0], (double)t[1], (double)t[2],
                   (double)root[0], (double)root[1], (double)root[2], (double)b[0], (double)b[1], (double)b[2],
                   (unsigned long)g_motion_overrides);
        }
    }
    if (__sync_add_and_fetch(&g_steps, 1) == 1)
        rs_log("OrbiSkate: [+%lu ms] noclip: first flight step, core 0x%lx substate %u v=(%.1f, %.1f, %.1f)", elapsed_ms(),
               (unsigned long)f.core, (unsigned)g_substate, (double)v[0], (double)v[1], (double)v[2]);
    g_reason = 0;
}

// Off-board layout the hook relies on (ReSkate offboard_flight_compatible): owner constructor, each substate's update in its
// vtable slot +0x18 and the velocity integration it does at +0x10. Read-only.
static int slot_is(uint64_t vtable, uint64_t slot, uint64_t function) {
    uint64_t at = g_base + vtable + slot;
    if (readable(at, 8, NULL, NULL) && u64_at(at) == g_base + function)
        return 1;
    rs_log("OrbiSkate: noclip: vtable 0x%lx slot +0x%lx is not 0x%lx: layout MISMATCH", (unsigned long)vtable, (unsigned long)slot,
           (unsigned long)function);
    return 0;
}

static int layout_matches(void) {
    static const char *const sites[] = {"offboard_ctor", "offboard_ground_vel", "offboard_slide_vel", "offboard_falling_vel"};
    for (size_t i = 0; i < sizeof(sites) / sizeof(sites[0]); i++)
        if (!checked_function(sites[i]))
            return 0;
    return slot_is(ADDR_SKATER_CORE_VTABLE, ADDR_CORE_VTABLE_PHYSICS_UPDATE, find_site("physics_update")->offset) &&
           slot_is(ADDR_OFFBOARD_VTABLE, ADDR_STATE_VTABLE_UPDATE, ADDR_OFFBOARD_UPDATE) &&
           slot_is(ADDR_FOLLOW_GROUND_VTABLE, ADDR_STATE_VTABLE_UPDATE, ADDR_FOLLOW_GROUND_UPDATE) &&
           slot_is(ADDR_FOLLOW_GROUND_SLIDE_VTABLE, ADDR_STATE_VTABLE_UPDATE, ADDR_FOLLOW_GROUND_SLIDE_UPDATE) &&
           slot_is(ADDR_FALLING_VTABLE, ADDR_STATE_VTABLE_UPDATE, ADDR_FALLING_UPDATE);
}

void hook_noclip(void) {
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x18  (17 bytes, no RIP use; the stack guard load follows)
    static const uint8_t pre_displaced[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                              0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x18};
    // push rbp; mov rbp,rsp; push rbx; push rax; mov rbx,rdi; mov rdi,[rdi+0x3b0]  (16 bytes, no RIP use)
    static const uint8_t post_displaced[16] = {0x55, 0x48, 0x89, 0xe5, 0x53, 0x50, 0x48, 0x89,
                                               0xfb, 0x48, 0x8b, 0xbf, 0xb0, 0x03, 0x00, 0x00};
    if (g_hooked)
        return;
    if (!cfg_enabled("noclip_hooks")) {
        g_reason = "noclip_hooks=0";
        rs_log("OrbiSkate: noclip_hooks disabled (noclip_hooks=0)");
        return;
    }
    if (!find_site("physics_update") || !find_site("core_physics_pre") || !find_site("core_physics_post") || !layout_matches()) {
        g_reason = "game layout mismatch";
        rs_log("OrbiSkate: noclip: off-board layout not verified, nothing hooked");
        return;
    }
    install_logging_hook("noclip_hooks", "core_physics_post", &g_post_detour, (void *)physics_post_hook, post_displaced,
                         sizeof(post_displaced), &g_post_hooked);
    if (g_post_hooked) // the pre hook only fills g_step, which only the post hook uses
        install_logging_hook("noclip_hooks", "core_physics_pre", &g_pre_detour, (void *)physics_pre_hook, pre_displaced,
                             sizeof(pre_displaced), &g_hooked);
    // skater_motion_apply: mov rax,[rdi]; vmovups xmm0,[rdi+0x4750]; vsubps xmm0,xmm0,[rdi+0x5870]  (19 bytes, no RIP use)
    if (g_hooked) {
        static const uint8_t motion_displaced[19] = {0x48, 0x8b, 0x07, 0xc5, 0xf8, 0x10, 0x87, 0x50, 0x47, 0x00,
                                                     0x00, 0xc5, 0xf8, 0x5c, 0x87, 0x70, 0x58, 0x00, 0x00};
        uint64_t at = checked_function("skater_motion_apply");
        if (cfg_enabled("noclip_hooks") && at && memcmp((const void *)at, motion_displaced, sizeof(motion_displaced)) == 0) {
            uint8_t patch[19];
            memset(patch, 0x90, sizeof(patch));
            memset(patch + 2, 0, 4);
            patch[0] = 0xff, patch[1] = 0x25; // jmp [rip+0] then the 8-byte hook address
            uint64_t hook = (uint64_t)(void *)motion_apply_hook;
            memcpy(patch + 6, &hook, 8);
            rs_motion_resume = at + sizeof(motion_displaced);
            apply_patch("noclip_motion_apply", "noclip_hooks", at, motion_displaced, sizeof(motion_displaced), at, patch, sizeof(patch));
            g_motion_hooked = memcmp((const void *)at, patch, sizeof(patch)) == 0;
        }
        rs_log("OrbiSkate: noclip: motion target hook %s", g_motion_hooked ? "installed (by hand)" : "NOT installed, the flight keeps the native target (bodies only)");
    }
    g_layout_ok = g_hooked;
    g_reason = g_hooked ? "ready (noclip off)" : "hook install failed";
}

// free_flight.h controller_flight_input + flight_velocity. View rows: right, up, backward (freecam note). Pad sticks -1000..1000
// (y grows downwards), triggers 0..255.
static float trigger(int v) { return v > 30 ? (float)(v - 30) / 225.0f : 0.0f; }

static void pad_velocity(const float *view, const OverlayPadFlight *pad, float v[3]) {
    const float dead = 7849.0f / 32767.0f * 1000.0f;
    float x = (float)pad->lx, y = -(float)pad->ly, mag = sqrtf(x * x + y * y), right = 0.0f, forward = 0.0f, length = 0.0f;
    float up = trigger(pad->r2) - trigger(pad->l2), scale;
    if (mag > dead) {
        float k = clampf((mag - dead) / (1000.0f - dead), 0.0f, 1.0f) / mag;
        right = x * k, forward = y * k;
    }
    for (int i = 0; i < 3; i++) {
        v[i] = view[i] * right - view[8 + i] * forward + (i == 1 ? up : 0.0f);
        length += v[i] * v[i];
    }
    scale = clampf(g_speed, 0.6f, 1500.0f) * ((pad->buttons & ORBIS_PAD_BUTTON_L3) ? 4.0f : 1.0f) /
            (length > 1.0f ? sqrtf(length) : 1.0f);
    for (int i = 0; i < 3; i++)
        v[i] *= scale;
}

// ReSkate debug_flight_tick: an idle request (hover) while the menu is open or the freecam has the camera and the stick.
void noclip_tick(uint64_t client) {
    float v[3] = {0.0f, 0.0f, 0.0f}, view[16];
    if (g_armed && !g_world_ready) // a level change drops the flight: it must not survive into the next map
        rs_noclip_set_armed(0);
    if (!g_armed || !g_hooked || !g_world_ready) // out of a level: no request, the last one expires
        return;
    if (!overlay_menu_open() && !rs_freecam_active()) {
        OverlayPadFlight pad;
        if (!rs_view_pose(client, view)) {
            g_reason = "no view pose: flight paused";
            return; // the last request expires, the hook forwards
        }
        overlay_pad_flight(&pad);
        pad_velocity(view, &pad, v);
    }
    g_vel[0] = v[0], g_vel[1] = v[1], g_vel[2] = v[2];
    g_vel_until = sceKernelGetProcessTime() + FLIGHT_VALID_US;
    static uint64_t s_diag_us;
    uint64_t now = sceKernelGetProcessTime();
    if (now - s_diag_us > 2000000u) { // ponytail: diagnostic while noclip is not confirmed on console, drop once it is
        s_diag_us = now;
        rs_log("OrbiSkate: noclip: %s, v (%.1f, %.1f, %.1f), substate %u, physics calls %lu, flight steps %lu",
               g_reason ? (const char *)g_reason : "flying", (double)v[0], (double)v[1], (double)v[2], (unsigned)g_substate,
               (unsigned long)g_calls, (unsigned long)g_steps);
    }
}

void rs_noclip_fill_status(RsNoclipStatus *out) {
    const char *reason = (const char *)g_reason;
    memset(out, 0, sizeof(*out));
    out->hooked = g_hooked;
    out->layout_ok = g_layout_ok;
    out->armed = g_armed;
    out->fly_speed = g_speed;
    out->physics_calls = g_calls;
    out->flight_steps = g_steps;
    out->core = g_core;
    out->substate = g_substate;
    snprintf(out->status, sizeof(out->status), "%s", reason ? reason : (out->armed ? "flying" : "ready (noclip off)"));
}

void rs_noclip_set_armed(int on) {
    g_alt_valid = 0;
    g_core = 0;
    g_vel_until = 0;
    g_armed = on && g_hooked;
    g_reason = g_armed ? "armed" : (g_hooked ? "ready (noclip off)" : "hooks not installed");
    rs_log("OrbiSkate: [+%lu ms] noclip: %s", elapsed_ms(), (const char *)g_reason);
}

int rs_noclip_armed(void) { return g_armed; }

int rs_noclip_flying(void) { return g_armed && sceKernelGetProcessTime() < g_vel_until; }

void rs_noclip_set_fly_speed(float speed) { g_speed = clampf(speed == speed ? speed : 20.0f, 0.6f, 1500.0f); }

void rs_skater_boost(float forward, float up) {
    g_boost_forward = clampf(forward, -200.0f, 200.0f);
    g_boost_up = clampf(up, -200.0f, 200.0f);
    g_boost_pending = 1;
}

#else // no off-board layout for this game version

void hook_noclip(void) { rs_log("OrbiSkate: noclip: no off-board layout for this game version, nothing hooked"); }
void rs_noclip_fill_status(RsNoclipStatus *out) {
    memset(out, 0, sizeof(*out));
    snprintf(out->status, sizeof(out->status), "not available on this game version");
}
void noclip_tick(uint64_t client) { (void)client; }
void rs_noclip_set_armed(int on) { (void)on; }
int rs_noclip_armed(void) { return 0; }
int rs_noclip_flying(void) { return 0; }
void rs_noclip_set_fly_speed(float speed) { (void)speed; }
void rs_skater_boost(float forward, float up) { (void)forward, (void)up; }
void rs_revert_boost_note_state(uint64_t selector, uint32_t chosen) { (void)selector, (void)chosen; }

#endif
