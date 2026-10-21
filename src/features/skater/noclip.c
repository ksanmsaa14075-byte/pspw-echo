// SPDX-License-Identifier: GPL-3.0-or-later
//
// Character-only noclip — PS 1.29.
// User rule: never touch the board; only while off-board; look-relative stick;
 // hold altitude when idle (PC gravity correction).
// Hot path: physics_core_step + skater_motion lead. notes/re/skater_noclip.md

#include "core/common.h"
#include "features/skater/noclip.h"
#include <math.h>

typedef void (*core_fn)(uint64_t core);
typedef void (*skater_motion_fn)(uint64_t rig, uint64_t context, const float *supplied, uint8_t flags);

static Detour g_physics_detour, g_motion_detour, g_step_detour;
static volatile int g_physics_hooked, g_motion_hooked, g_step_hooked;
static volatile int g_armed;
static volatile float g_fly_speed = 20.0f;
/* Stick / triggers from overlay (not world velocity). */
static volatile float g_in_right, g_in_forward, g_in_up;
static volatile int g_in_boost;
/* Last computed world velocity (after look basis + altitude hold). */
static volatile float g_vel_x, g_vel_y, g_vel_z;
static volatile uint64_t g_physics_calls, g_motion_calls, g_step_calls;
static volatile uint64_t g_apply_ok, g_apply_fail;
static volatile uint64_t g_sticky_core;
/* One-shot boost request (m/s along the skater facing and up), applied at the next physics step while off-board. */
static volatile float g_boost_forward, g_boost_up;
static volatile int g_boost_pending;
static volatile uint32_t g_boost_done;
static volatile uint32_t g_last_board_parts, g_last_rig_parts;
static volatile uint32_t g_fail_stage;
static volatile uint32_t g_last_wrote;
static volatile uint64_t g_motion_leads;
static volatile uint32_t g_last_phys_state;
static volatile int g_alt_valid;
static volatile float g_alt_y;
static char g_status[96] = "hooks not installed";

enum {
    kCoreBoard = 0x430,
    kCoreRig = 0x438,
    kCoreContext = 0x3c0,
    kCoreOffboardIface = 0x3b0, /* active movement iface */
    kCoreOffboardSlot = 0x3a8,  /* stored offboard controller — sub_822A960 case 504 */
    kPartsPtr = 0x20,
    kBodyOwner = 0x10,
    kRigInner = 0x2f10,
    kRigPhys = 0x4640,
    kRigBackCore = 0x4630,
    kRigTransform = 0x4720,
    kCtxDt = 0x17cc,
    /* sub_822A960 writes chosen state a2 to ctx+0x13F8 and +0x1400 (PC reads +0x1414). */
    kCtxPhysicsState = 0x13f8,
    kCtxPhysicsStateAlt = 0x1400,
    kPhysOffboard = 504,
    kPhysWipeout = 300,
    kBodyFlags = 0x60,
    kBodyVel = 0x70,
    kBodyStride = 0x130,
    kMaxParts = 48,
    kRigPartCount = 26, /* PC layout — never write the 9-body board list */
};

static int peek_u64(uint64_t at, uint64_t *out) {
    if (!readable(at, 8, NULL, NULL))
        return 0;
    *out = *(const volatile uint64_t *)at;
    return 1;
}

static int peek_u32(uint64_t at, uint32_t *out) {
    if (!readable(at, 4, NULL, NULL))
        return 0;
    *out = *(const volatile uint32_t *)at;
    return 1;
}

static int peek_f32(uint64_t at, float *out) {
    if (!readable(at, 4, NULL, NULL))
        return 0;
    *out = *(const volatile float *)at;
    return 1;
}

static int poke_bytes(uint64_t at, const void *src, size_t n) {
    if (!readable(at, n, NULL, NULL))
        return 0;
    memcpy((void *)at, src, n);
    return 1;
}

static float clampf(float v, float lo, float hi) {
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return v;
}

static int armed_now(void) {
    return g_armed && cfg_enabled("noclip");
}

static void log_probe(uint64_t core, uint32_t bn, uint32_t rn, const char *why) {
    static uint64_t s_next;
    uint64_t board = 0, rig = 0, now = elapsed_ms();
    if (now < s_next)
        return;
    s_next = now + 2500;
    peek_u64(core + kCoreBoard, &board);
    peek_u64(core + kCoreRig, &rig);
    rs_log("OrbiSkate: noclip probe core=0x%lx board=0x%lx rig=0x%lx bn=%u rn=%u state=%u stage=%u (%s)",
           (unsigned long)core, (unsigned long)board, (unsigned long)rig, (unsigned)bn, (unsigned)rn,
           (unsigned)g_last_phys_state, (unsigned)g_fail_stage, why);
}

static int write_body_vel(uint64_t body, const float vel[3]) {
    uint32_t flags = 0;
    float xyzw[4] = {0, 0, 0, 0};
    if (!body || !peek_u32(body + kBodyFlags, &flags))
        return 0;
    if (!readable(body + kBodyVel, sizeof(xyzw), NULL, NULL))
        return 0;
    memcpy(xyzw, (const void *)(body + kBodyVel), sizeof(xyzw));
    xyzw[0] = vel[0];
    xyzw[1] = vel[1];
    xyzw[2] = vel[2];
    if (!poke_bytes(body + kBodyVel, xyzw, sizeof(xyzw)))
        return 0;
    flags |= 8u;
    return poke_bytes(body + kBodyFlags, &flags, sizeof(flags));
}

static int parts_via_owner(uint64_t obj, uint64_t *parts_out, uint32_t *n_out) {
    uint64_t owner = 0, parts = 0;
    uint32_t n = 0;
    if (!obj || !peek_u64(obj + kBodyOwner, &owner) || !owner)
        return 0;
    if (!peek_u64(owner + kPartsPtr, &parts) || !parts)
        return 0;
    if (!peek_u32(parts, &n) || n < 1 || n > kMaxParts)
        return 0;
    *parts_out = parts;
    *n_out = n;
    return 1;
}

static int parts_direct(uint64_t obj, uint64_t *parts_out, uint32_t *n_out) {
    uint64_t parts = 0;
    uint32_t n = 0;
    if (!obj || !peek_u64(obj + kPartsPtr, &parts) || !parts)
        return 0;
    if (!peek_u32(parts, &n) || n < 1 || n > kMaxParts)
        return 0;
    *parts_out = parts;
    *n_out = n;
    return 1;
}

static uint32_t write_parts(uint64_t parts, uint32_t count, const float vel[3]) {
    uint32_t wrote = 0, i;
    for (i = 0; i < count; i++) {
        if (write_body_vel(parts + (uint64_t)i * kBodyStride, vel))
            wrote++;
    }
    return wrote;
}

static int resolve_rig_parts(uint64_t rig, uint64_t *parts_out, uint32_t *n_out) {
    uint64_t inner = 0, phys = 0;
    if (!rig)
        return 0;
    if (peek_u64(rig + kRigPhys, &phys) && phys &&
        (parts_via_owner(phys, parts_out, n_out) || parts_direct(phys, parts_out, n_out)))
        return 1;
    if (peek_u64(rig + kRigInner, &inner) && inner &&
        (parts_via_owner(inner, parts_out, n_out) || parts_direct(inner, parts_out, n_out)))
        return 1;
    return parts_via_owner(rig, parts_out, n_out) || parts_direct(rig, parts_out, n_out);
}

/* Read committed physics enum (sub_822A960 → ctx+0x13F8 / +0x1400). */
static int core_phys_state(uint64_t core, uint32_t *state_out) {
    uint64_t ctx = 0;
    uint32_t state = 0, alt = 0;
    if (!peek_u64(core + kCoreContext, &ctx) || !ctx)
        return 0;
    if (!peek_u32(ctx + kCtxPhysicsState, &state))
        return 0;
    /* Prefer a2 at +0x13F8; if zero/odd, fall back to mirrored +0x1400. */
    if ((state == 0 || state > 800u) && peek_u32(ctx + kCtxPhysicsStateAlt, &alt) && alt > 0 && alt <= 800u)
        state = alt;
    *state_out = state;
    g_last_phys_state = state;
    return 1;
}

/*
 * Character flight only off-board. 504 = on foot; 500–599 band is the offboard
 * family; 300 = wipeout. Everything else (100 riding, 200 air on board, …) stays off.
 */
static int state_allows_char_flight(uint32_t state) {
    if (state == (uint32_t)kPhysWipeout || state == (uint32_t)kPhysOffboard)
        return 1;
    if (state >= 500u && state < 600u)
        return 1;
    return 0;
}

static int core_offboard_iface_active(uint64_t core) {
    uint64_t iface = 0, slot = 0;
    if (!peek_u64(core + kCoreOffboardIface, &iface) || !iface)
        return 0;
    if (!peek_u64(core + kCoreOffboardSlot, &slot) || !slot)
        return 0;
    /* While on foot, apply_physics_state installs *(core+0x3A8) at +0x3B0. */
    return iface == slot;
}

static int core_is_offboard(uint64_t core) {
    uint32_t state = 0;
    if (core_offboard_iface_active(core))
        return 1;
    if (!core_phys_state(core, &state))
        return 0;
    return state_allows_char_flight(state);
}

/*
 * PC free_flight.h flight_velocity(view):
 *   v[i] = view[i]*right - view[8+i]*forward + (i==1 ? up : 0)
 * Use skater transform as look basis until a camera view matrix is wired.
 */
static int look_basis_velocity(uint64_t rig, float out_vel[3]) {
    float right = clampf(g_in_right, -1.0f, 1.0f);
    float forward = clampf(g_in_forward, -1.0f, 1.0f);
    float up = clampf(g_in_up, -1.0f, 1.0f);
    float speed = g_fly_speed;
    float length = 0.0f, scale;
    int i;

    out_vel[0] = out_vel[1] = out_vel[2] = 0.0f;
    if (!(speed >= 0.6f))
        speed = 20.0f;
    if (speed > 1500.0f)
        speed = 1500.0f;

    if (readable(rig + kRigTransform, 64, NULL, NULL)) {
        const float *view = (const float *)(rig + kRigTransform);
        for (i = 0; i < 3; i++) {
            out_vel[i] = view[i] * right - view[8 + i] * forward + (i == 1 ? up : 0.0f);
            length += out_vel[i] * out_vel[i];
        }
    } else {
        /* Fallback world axes if transform unreadable. */
        out_vel[0] = right;
        out_vel[1] = up;
        out_vel[2] = -forward;
        length = out_vel[0] * out_vel[0] + out_vel[1] * out_vel[1] + out_vel[2] * out_vel[2];
    }

    if (length < 1e-8f)
        return 1; /* idle — zeros; altitude hold adds Y separately */
    scale = speed * (g_in_boost ? 4.0f : 1.0f) / sqrtf(length);
    out_vel[0] *= scale;
    out_vel[1] *= scale;
    out_vel[2] *= scale;
    return 1;
}

/* PC: clamp tracked altitude to height±3, add (alt-height)*12 on Y (cap ±8). */
static void apply_altitude_hold(float height, float dt, float user_up_vel, float vel[3]) {
    if (!(height == height) || height > 1000000.0f || height < -1000000.0f)
        return;
    if (!g_alt_valid) {
        g_alt_y = height;
        g_alt_valid = 1;
    }
    g_alt_y = clampf(g_alt_y, height - 3.0f, height + 3.0f);
    vel[1] += clampf((g_alt_y - height) * 12.0f, -8.0f, 8.0f);
    if (dt > 0.0f && dt <= 0.1f)
        g_alt_y += user_up_vel * dt;
}

static void apply_velocity(uint64_t core) {
    float vel[3] = {0, 0, 0};
    float user_y = 0.0f, height = 0.0f, dt = 0.0f;
    uint64_t board = 0, rig = 0, ctx = 0, rig_parts = 0;
    uint32_t bn = 0, rn = 0, wrote_r = 0, state = 0;

    g_fail_stage = 0;
    if (!core_phys_state(core, &state)) {
        g_fail_stage = 2;
        g_alt_valid = 0;
        g_vel_x = g_vel_y = g_vel_z = 0;
        snprintf(g_status, sizeof(g_status), "no phys state");
        return;
    }
    /* Character flight only while off-board — never while riding. */
    if (!core_is_offboard(core)) {
        g_alt_valid = 0;
        g_vel_x = g_vel_y = g_vel_z = 0;
        snprintf(g_status, sizeof(g_status), "blocked riding state=%u — hop off", (unsigned)state);
        return;
    }

    if (!peek_u64(core + kCoreBoard, &board) || !board) {
        g_fail_stage = 1;
        __sync_add_and_fetch(&g_apply_fail, 1);
        return;
    }
    /* Board count is diagnostics only — never written. */
    {
        uint64_t board_parts = 0;
        if (!parts_via_owner(board, &board_parts, &bn))
            (void)parts_direct(board, &board_parts, &bn);
    }
    g_last_board_parts = bn;

    if (!peek_u64(core + kCoreRig, &rig) || !rig) {
        g_fail_stage = 3;
        __sync_add_and_fetch(&g_apply_fail, 1);
        log_probe(core, bn, 0, "no rig");
        return;
    }
    if (!resolve_rig_parts(rig, &rig_parts, &rn)) {
        g_fail_stage = 7;
        __sync_add_and_fetch(&g_apply_fail, 1);
        log_probe(core, bn, rn, "rig parts fail");
        snprintf(g_status, sizeof(g_status), "apply fail stage=%u", g_fail_stage);
        return;
    }
    /* Hard guard: 9 bodies = board layout. Never poke those. */
    if (rn != (uint32_t)kRigPartCount) {
        g_fail_stage = 9;
        g_vel_x = g_vel_y = g_vel_z = 0;
        snprintf(g_status, sizeof(g_status), "refuse parts=%u (want 26 skater)", (unsigned)rn);
        log_probe(core, bn, rn, "not skater layout");
        return;
    }

    if (!look_basis_velocity(rig, vel)) {
        g_fail_stage = 8;
        __sync_add_and_fetch(&g_apply_fail, 1);
        return;
    }
    user_y = vel[1];

    if (readable(rig + kRigTransform, 64, NULL, NULL))
        height = ((const float *)(rig + kRigTransform))[13];
    if (peek_u64(core + kCoreContext, &ctx) && ctx)
        peek_f32(ctx + kCtxDt, &dt);
    apply_altitude_hold(height, dt, user_y, vel);

    g_vel_x = vel[0];
    g_vel_y = vel[1];
    g_vel_z = vel[2];

    wrote_r = write_parts(rig_parts, rn, vel);
    g_last_rig_parts = rn;
    g_last_wrote = wrote_r;

    if (wrote_r) {
        __sync_add_and_fetch(&g_apply_ok, 1);
        snprintf(g_status, sizeof(g_status),
                 "char %u/%u lead=%llu state=%u v=(%.0f,%.0f,%.0f)", wrote_r, rn,
                 (unsigned long long)g_motion_leads, (unsigned)state, vel[0], vel[1], vel[2]);
        return;
    }

    __sync_add_and_fetch(&g_apply_fail, 1);
    log_probe(core, bn, rn, "apply fail");
    snprintf(g_status, sizeof(g_status), "apply fail stage=%u state=%u", g_fail_stage, (unsigned)state);
}


/* Adds a velocity to every body of the skater rig (never the board), once. Off-board only. */
static void apply_boost(uint64_t core) {
    uint64_t rig = 0, parts = 0;
    uint32_t n = 0, i, hit = 0;
    float add[3] = {0, 0, 0}, fwd = g_boost_forward, up = g_boost_up;
    if (!g_boost_pending || !core_is_offboard(core))
        return;
    if (!peek_u64(core + kCoreRig, &rig) || !rig || !resolve_rig_parts(rig, &parts, &n) || n != (uint32_t)kRigPartCount)
        return;
    if (readable(rig + kRigTransform, 64, NULL, NULL)) {
        const float *view = (const float *)(rig + kRigTransform);
        for (i = 0; i < 3; i++)
            add[i] = -view[8 + i] * fwd;
    }
    add[1] += up;
    for (i = 0; i < n; i++) {
        uint64_t body = parts + (uint64_t)i * kBodyStride;
        float v[3];
        if (!readable(body + kBodyVel, 12, NULL, NULL))
            continue;
        memcpy(v, (const void *)(body + kBodyVel), sizeof(v));
        v[0] += add[0];
        v[1] += add[1];
        v[2] += add[2];
        hit += write_body_vel(body, v);
    }
    g_boost_pending = 0;
    g_boost_done++;
    rs_log("OrbiSkate: [+%lu ms] boost: forward %.1f up %.1f on %u/%u bodies (core 0x%lx)", elapsed_ms(), (double)fwd, (double)up, hit,
           n, (unsigned long)core);
}

static void try_apply(uint64_t core) {
    uint64_t board = 0;
    if (!armed_now())
        return;
    if (g_sticky_core && core != g_sticky_core)
        return;
    if (!peek_u64(core + kCoreBoard, &board) || !board)
        return;
    if (!readable(board + kBodyVel, 16, NULL, NULL))
        return;
    if (!g_sticky_core)
        g_sticky_core = core;
    apply_velocity(core);
}

static void physics_update_hook(uint64_t core) {
    __sync_add_and_fetch(&g_physics_calls, 1);
    ((core_fn)g_physics_detour.StubPtr)(core);
    (void)core;
}

static void physics_core_step_hook(uint64_t core) {
    __sync_add_and_fetch(&g_step_calls, 1);
    ((core_fn)g_step_detour.StubPtr)(core);
    if (g_step_calls < 120)
        return;
    if (g_boost_pending && (!g_sticky_core || core == g_sticky_core))
        apply_boost(core);
    try_apply(core);
}

static const float *lead_motion_target(uint64_t rig, uint64_t context, const float *supplied, float *target_out) {
    uint64_t core = 0, core_rig = 0, core_ctx = 0;
    float dt = 0.0f, root[3];
    int i;

    if (!supplied || !readable((uint64_t)(uintptr_t)supplied, 64, NULL, NULL))
        return supplied;
    if (!peek_u64(rig + kRigBackCore, &core) || !core)
        return supplied;
    if (g_sticky_core && core != g_sticky_core)
        return supplied;
    if (!peek_u64(core + kCoreRig, &core_rig) || core_rig != rig)
        return supplied;
    if (!peek_u64(core + kCoreContext, &core_ctx) || core_ctx != context)
        return supplied;
    if (!core_is_offboard(core))
        return supplied;
    if (!peek_f32(context + kCtxDt, &dt) || !(dt > 0.0f) || !(dt <= 0.1f))
        return supplied;

    if (readable(rig + kRigTransform, 64, NULL, NULL)) {
        const float *m = (const float *)(rig + kRigTransform);
        root[0] = m[12];
        root[1] = m[13];
        root[2] = m[14];
    } else {
        root[0] = supplied[12];
        root[1] = supplied[13];
        root[2] = supplied[14];
    }
    for (i = 0; i < 3; i++) {
        if (!(root[i] == root[i]) || root[i] > 1000000.0f || root[i] < -1000000.0f)
            return supplied;
    }

    memcpy(target_out, supplied, 64);
    target_out[12] = root[0] + g_vel_x * dt;
    target_out[13] = root[1] + g_vel_y * dt;
    target_out[14] = root[2] + g_vel_z * dt;
    __sync_add_and_fetch(&g_motion_leads, 1);
    return target_out;
}

static void skater_motion_hook(uint64_t rig, uint64_t context, const float *supplied, uint8_t flags) {
    float led[16] __attribute__((aligned(16)));
    const float *motion = supplied;
    __sync_add_and_fetch(&g_motion_calls, 1);
    if (armed_now())
        motion = lead_motion_target(rig, context, supplied, led);
    ((skater_motion_fn)g_motion_detour.StubPtr)(rig, context, motion, flags);
}

void hook_noclip(void) {
    static const uint8_t physics_disp[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x48, 0x89, 0xfb,
                                             0x48, 0x8b, 0xbf, 0xb0, 0x03, 0x00, 0x00};
    static const uint8_t motion_disp[18] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                            0x54, 0x53, 0x48, 0x81, 0xec, 0xa0, 0x00, 0x00, 0x00};
    static const uint8_t step_disp[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x48, 0x89, 0xfb,
                                          0x48, 0x8b, 0xbf, 0x20, 0x04, 0x00, 0x00};

    g_armed = 0;
    g_alt_valid = 0;

    if (!g_step_hooked)
        install_logging_hook("noclip_hooks", "physics_core_step", &g_step_detour, (void *)physics_core_step_hook,
                             step_disp, sizeof(step_disp), &g_step_hooked);
    if (!g_physics_hooked)
        install_logging_hook("noclip_hooks", "physics_update", &g_physics_detour, (void *)physics_update_hook,
                             physics_disp, sizeof(physics_disp), &g_physics_hooked);
    if (!g_motion_hooked)
        install_logging_hook("noclip_hooks", "skater_motion", &g_motion_detour, (void *)skater_motion_hook,
                             motion_disp, sizeof(motion_disp), &g_motion_hooked);

    snprintf(g_status, sizeof(g_status), g_step_hooked ? "hooks ready (noclip off)" : "hook install failed");
}

void rs_noclip_fill_status(RsNoclipStatus *out) {
    if (!out)
        return;
    g_armed = cfg_enabled("noclip") ? 1 : 0;
    memset(out, 0, sizeof(*out));
    out->physics_hooked = g_physics_hooked;
    out->motion_hooked = g_motion_hooked;
    out->step_hooked = g_step_hooked;
    out->noclip_armed = armed_now();
    out->fly_speed = g_fly_speed;
    out->physics_calls = g_physics_calls;
    out->motion_calls = g_motion_calls;
    out->step_calls = g_step_calls;
    out->apply_ok = g_apply_ok;
    out->apply_fail = g_apply_fail;
    out->sticky_core = g_sticky_core;
    out->last_board_parts = g_last_board_parts;
    out->last_rig_parts = g_last_rig_parts;
    strncpy(out->status, g_status, sizeof(out->status) - 1);
}

void rs_noclip_set_armed(int on) {
    g_armed = on ? 1 : 0;
    g_sticky_core = 0;
    g_alt_valid = 0;
    g_in_right = g_in_forward = g_in_up = 0;
    g_vel_x = g_vel_y = g_vel_z = 0;
    snprintf(g_status, sizeof(g_status), on ? "armed — hop off board to fly" : (g_step_hooked ? "hooks ready" : "off"));
}

void rs_noclip_set_fly_speed(float speed) {
    if (speed < 0.6f)
        speed = 0.6f;
    if (speed > 1500.0f)
        speed = 1500.0f;
    g_fly_speed = speed;
}

void rs_noclip_set_desired_vel(float x, float y, float z) {
    /* Legacy: treat as already-world; also clear stick so look_basis idle path isn't mixed. */
    g_in_right = g_in_forward = g_in_up = 0;
    g_in_boost = 0;
    g_vel_x = x;
    g_vel_y = y;
    g_vel_z = z;
}

void rs_noclip_set_flight_input(float right, float forward, float up, int boost) {
    g_in_right = right;
    g_in_forward = forward;
    g_in_up = up;
    g_in_boost = boost ? 1 : 0;
}

void rs_noclip_on_tick(int menu_open) {
    g_armed = cfg_enabled("noclip") ? 1 : 0;
    if (!g_armed)
        g_alt_valid = 0;
    (void)menu_open;
}

void rs_skater_boost(float forward, float up) {
    g_boost_forward = clampf(forward, -200.0f, 200.0f);
    g_boost_up = clampf(up, -200.0f, 200.0f);
    g_boost_pending = 1;
}
