// SPDX-License-Identifier: GPL-3.0-or-later
//
// Noclip: off-board flight, the skater only (never the board).
// ReSkate: Extension/Skater/client_noclip.cpp (noclip_apply_velocity) and offboard_flight.cpp (sync_offboard_flight_velocity).
// notes/re/skater_noclip.md
//
// One hook, physics_update(core) (core vtable slot +0x50), which runs the active movement controller [core+0x3b0].
// PS4 difference: the game's skater_motion is inlined in every off-board substate update, so ReSkate's motion target
// override has no hook point. Instead the active substate's velocity (+0x10, which its update integrates into the motion
// target) is set before the original runs, and set again with the skeleton body velocities after it.
// Disarmed (noclip=0, no boost pending), the hook only forwards.

#include "core/common.h"
#include "features/skater/noclip.h"
#include <math.h>

#if defined(ADDR_OFFBOARD_VTABLE)

typedef void (*core_fn)(uint64_t core);

static Detour g_detour;
static volatile int g_hooked, g_layout_ok;
static volatile float g_speed = 20.0f;
static volatile float g_in_right, g_in_forward, g_in_up;
static volatile int g_in_boost;
static volatile float g_boost_forward, g_boost_up;
static volatile int g_boost_pending;
static volatile uint64_t g_calls, g_steps, g_core;
static volatile uint64_t g_core_seen_ms;
static volatile uint32_t g_substate;
static const char *volatile g_reason = "hooks not installed";
static int g_alt_valid;
static float g_alt;

typedef struct {
    uint64_t core, ctx, parent, rig, parts;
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
    if (!readable(core, ADDR_CORE_RIG + 8, NULL, NULL) || u64_at(core) != g_base + ADDR_SKATER_CORE_VTABLE)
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
    g_substate = 4;
    return 0;
}

// Flight velocity. PS4 has no camera matrix wired yet: the left stick still goes to the game, which turns the skater toward it
// (camera relative), and the flight follows the skater's flattened forward axis (Frostbite LinearTransform row 2) at the stick's
// magnitude. Triggers add up/down, L3 multiplies by 4, as free_flight.h flight_velocity.
static void flight_velocity(const Flight *f, float v[3]) {
    const float *m = (const float *)(f->rig + ADDR_RIG_TARGET);
    float right = clampf(g_in_right, -1.0f, 1.0f), forward = clampf(g_in_forward, -1.0f, 1.0f);
    float stick = sqrtf(right * right + forward * forward);
    float fx = m[8], fz = m[10], flat = sqrtf(fx * fx + fz * fz), length, scale;
    if (stick > 1.0f)
        stick = 1.0f;
    if (!(flat > 0.1f) || !(flat < 10.0f))
        fx = fz = flat = 0.0f, stick = 0.0f, flat = 1.0f;
    v[0] = fx / flat * stick;
    v[1] = clampf(g_in_up, -1.0f, 1.0f);
    v[2] = fz / flat * stick;
    length = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    scale = clampf(g_speed, 0.6f, 1500.0f) * (g_in_boost ? 4.0f : 1.0f) / (length > 1.0f ? length : 1.0f);
    v[0] *= scale, v[1] *= scale, v[2] *= scale;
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

static void physics_update_hook(uint64_t core) {
    Flight f;
    float v[3] = {0, 0, 0}, *sv;
    int armed = 0, active = 0;
    __sync_add_and_fetch(&g_calls, 1);
    if (g_layout_ok && ((armed = cfg_enabled("noclip")) || g_boost_pending) && resolve(core, &f) && owns(core)) {
        active = offboard(&f);
        if (!active && armed)
            g_reason = "riding: hop off the board", g_alt_valid = 0;
        if (active && armed && f.dt > 0.0f && (sv = substate_velocity(&f)) != 0) {
            // Before the update: its motion target becomes position + this velocity * dt.
            flight_velocity(&f, v);
            if (g_alt_valid)
                v[1] += clampf((g_alt - ((const float *)(f.rig + ADDR_RIG_TARGET))[13]) * 12.0f, -8.0f, 8.0f);
            if (finite3(v, 6000.0f) && finite3(sv, 100000.0f))
                sv[0] = v[0], sv[1] = v[1], sv[2] = v[2];
        }
    }

    ((core_fn)g_detour.StubPtr)(core);

    if (!active)
        return;
    if (!offboard(&f)) { // the update itself left the off-board state
        g_alt_valid = 0;
        return;
    }
    if (g_boost_pending)
        apply_boost(&f);
    if (!armed)
        return;
    if (!(f.dt > 0.0f)) {
        g_alt_valid = 0;
        return;
    }
    // ReSkate noclip_apply_velocity: altitude hold against gravity drift, then XYZ at +0x70 and dirty bit 8 at +0x60 of
    // each skeleton velocity body (1..23), after the movement-state update.
    {
        float height = ((const float *)(f.rig + ADDR_RIG_TARGET))[13], wanted;
        if (!(height == height) || height > 1000000.0f || height < -1000000.0f) {
            g_reason = "invalid flight altitude";
            return;
        }
        flight_velocity(&f, v);
        wanted = v[1];
        if (!g_alt_valid)
            g_alt = height, g_alt_valid = 1;
        g_alt = clampf(g_alt, height - 3.0f, height + 3.0f);
        v[1] += clampf((g_alt - height) * 12.0f, -8.0f, 8.0f);
        g_alt += wanted * f.dt;
    }
    if (!finite3(v, 6000.0f))
        return;
    if ((sv = substate_velocity(&f)) != 0 && finite3(sv, 100000.0f))
        sv[0] = v[0], sv[1] = v[1], sv[2] = v[2];
    write_bodies(&f, v, 0);
    if (__sync_add_and_fetch(&g_steps, 1) == 1)
        rs_log("OrbiSkate: [+%lu ms] noclip: first flight step, core 0x%lx substate %u v=(%.1f, %.1f, %.1f)", elapsed_ms(),
               (unsigned long)core, (unsigned)g_substate, (double)v[0], (double)v[1], (double)v[2]);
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
    // push rbp; mov rbp,rsp; push r14; push rbx; mov rbx,rdi; mov rdi,[rdi+0x3b0]  (17 bytes, no RIP use)
    static const uint8_t displaced[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x48, 0x89,
                                          0xfb, 0x48, 0x8b, 0xbf, 0xb0, 0x03, 0x00, 0x00};
    if (g_hooked)
        return;
    if (!cfg_enabled("noclip_hooks")) {
        g_reason = "noclip_hooks=0";
        rs_log("OrbiSkate: noclip_hooks disabled (noclip_hooks=0)");
        return;
    }
    if (!find_site("physics_update") || !layout_matches()) {
        g_reason = "game layout mismatch";
        rs_log("OrbiSkate: noclip: off-board layout not verified, nothing hooked");
        return;
    }
    install_logging_hook("noclip_hooks", "physics_update", &g_detour, (void *)physics_update_hook, displaced, sizeof(displaced),
                         &g_hooked);
    g_layout_ok = g_hooked;
    g_reason = g_hooked ? "ready (noclip off)" : "hook install failed";
}

void rs_noclip_fill_status(RsNoclipStatus *out) {
    const char *reason = (const char *)g_reason;
    memset(out, 0, sizeof(*out));
    out->hooked = g_hooked;
    out->layout_ok = g_layout_ok;
    out->armed = cfg_enabled("noclip");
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
    g_reason = on ? "armed: hop off the board" : (g_hooked ? "ready (noclip off)" : "hooks not installed");
}

void rs_noclip_set_fly_speed(float speed) { g_speed = clampf(speed == speed ? speed : 20.0f, 0.6f, 1500.0f); }

// free_flight.h controller_flight_input, from the PS4 pad (sticks and triggers 0..255, stick up = 0).
void rs_noclip_set_pad(int lx, int ly, int l2, int r2, int l3) {
    const float deadzone = 7849.0f / 32767.0f;
    float fx = (float)(lx - 128) / 127.0f, fy = (float)(128 - ly) / 127.0f, mag = sqrtf(fx * fx + fy * fy);
    float t2 = clampf(((float)l2 - 30.0f) / 225.0f, 0.0f, 1.0f), t1 = clampf(((float)r2 - 30.0f) / 225.0f, 0.0f, 1.0f);
    if (mag > deadzone) {
        float scale = clampf((mag - deadzone) / (1.0f - deadzone), 0.0f, 1.0f) / mag;
        g_in_right = fx * scale, g_in_forward = fy * scale;
    } else {
        g_in_right = g_in_forward = 0.0f;
    }
    g_in_up = t1 - t2;
    g_in_boost = l3 ? 1 : 0;
}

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
void rs_noclip_set_armed(int on) { (void)on; }
void rs_noclip_set_fly_speed(float speed) { (void)speed; }
void rs_noclip_set_pad(int lx, int ly, int l2, int r2, int l3) { (void)lx, (void)ly, (void)l2, (void)r2, (void)l3; }
void rs_skater_boost(float forward, float up) { (void)forward, (void)up; }

#endif
