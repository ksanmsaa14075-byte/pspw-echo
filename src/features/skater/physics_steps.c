// SPDX-License-Identifier: GPL-3.0-or-later
//
// The skater's physics steps for plugins (physics_step, permission events.physics), as ReSkate's skater_events / skater_physics:
// at the skeleton response `(rig, wipeout, dt)` the core step ends with, after the rig's contact processing, each step's contacts
// per body, the physics state, the offboard flags (ragdoll, in the air) and the board's or pelvis' velocity are read.
// ReSkate: Extension/Skater/skater_physics.cpp read_step, read_contacts; no_bail.cpp skeleton_response. notes/re/skater_body_contacts.md
// ponytail: no poses, contact points or normals (events.physics.geometry), add with a plugin that asks for them.

#include "core/common.h"
#include "features/skater/physics_steps.h"
#include <math.h>

#if defined(ADDR_CONTACT_RECORDS)

#define MOST_STEPS 128 // ReSkate keeps 512; a client tick sees a handful

typedef void (*skeleton_fn)(uint64_t rig, int wipeout, float dt);

static Detour g_detour;
static volatile int g_hooked, g_wanted, g_lock;
static RsPhysicsStep g_ring[MOST_STEPS];
static size_t g_head, g_count;

static uint64_t u64_at(uint64_t a) { return *(const volatile uint64_t *)a; }
static float speed(float v) { return isfinite(v) && v > 0 && v < 1000 ? v : 0; }
static int finite3(const float *v) {
    for (int i = 0; i < 3; i++)
        if (!isfinite(v[i]) || fabsf(v[i]) >= 1000)
            return 0;
    return 1;
}

// Body `index` of a physics (board or skeleton) when its layout holds: velocity, and spin when asked.
static int body_motion(uint64_t physics, uint32_t count, uint32_t index, float velocity[3], float spin[3]) {
    if (!physics || !readable(physics + ADDR_PHYSICS_BODIES, 8, NULL, NULL))
        return 0;
    uint64_t bodies = u64_at(physics + ADDR_PHYSICS_BODIES);
    if (!bodies || !readable(bodies, count * ADDR_BODY_SIZE, NULL, NULL) || *(const volatile uint32_t *)bodies != count)
        return 0;
    uint64_t at = bodies + index * ADDR_BODY_SIZE;
    if (u64_at(at + ADDR_BODY_OWNER) != physics)
        return 0;
    memcpy(velocity, (const void *)(at + ADDR_BODY_VELOCITY), 12);
    if (spin)
        memcpy(spin, (const void *)(at + ADDR_BODY_SPIN), 12);
    return finite3(velocity) && (!spin || finite3(spin));
}

static void read_step(uint64_t rig, int wipeout, float dt, RsPhysicsStep *s) {
    memset(s, 0, sizeof(*s));
    s->at = (double)sceKernelGetProcessTime() / 1000.0;
    s->seconds = dt;
    s->wipeout = wipeout != 0;
    if (!readable(rig, ADDR_RIG_CORE + 8, NULL, NULL))
        return;
    uint64_t core = u64_at(rig + ADDR_RIG_CORE);
    if (core && readable(core, ADDR_CORE_RIG + 8, NULL, NULL) && u64_at(core + ADDR_CORE_RIG) == rig) {
        uint64_t ctx = u64_at(core + ADDR_CORE_CONTEXT);
        if (ctx && readable(ctx + ADDR_CTX_PHYSICS_STATE, 4, NULL, NULL)) {
            uint32_t state = *(const volatile uint32_t *)(ctx + ADDR_CTX_PHYSICS_STATE);
            s->state = state, s->has_state = 1;
            // On the board by the physics state; off it (on foot, and through a whole bail) by the offboard flags.
            int offboard = state == ADDR_PHYSICS_STATE_OFFBOARD, known = 0;
            uint8_t ragdoll = 0, air = 0;
            uint64_t trick = offboard ? u64_at(core + ADDR_CORE_TRICK_STATE) : 0;
            uint64_t flags = trick && readable(trick + ADDR_TRICK_OFFBOARD_FLAGS, 8, NULL, NULL) ? u64_at(trick + ADDR_TRICK_OFFBOARD_FLAGS) : 0;
            if (flags && readable(flags + ADDR_OFFBOARD_FLAG_AIR, ADDR_OFFBOARD_FLAG_RAGDOLL + 1 - ADDR_OFFBOARD_FLAG_AIR, NULL, NULL)) {
                ragdoll = *(const volatile uint8_t *)(flags + ADDR_OFFBOARD_FLAG_RAGDOLL);
                air = *(const volatile uint8_t *)(flags + ADDR_OFFBOARD_FLAG_AIR);
                known = 1;
            }
            s->airborne = state == 200 || state == 201 || (known && air); // PHYSICS_AIR, KNOWN_AIR
            if (!offboard || known)
                s->has_ragdoll = 1, s->ragdoll = known && ragdoll;
            uint64_t holder = u64_at(core + ADDR_CORE_BOARD);
            uint64_t board_physics = holder && readable(holder + ADDR_HOLDER_BOARD_PHYSICS, 8, NULL, NULL) ? u64_at(holder + ADDR_HOLDER_BOARD_PHYSICS) : 0;
            uint64_t rig_physics = u64_at(rig + ADDR_RIG_PHYSICS);
            float board[3], pelvis[3], spin[3];
            if (rig_physics && readable(rig_physics, 8, NULL, NULL) && u64_at(rig_physics) == g_base + ADDR_SKELETON_PHYSICS_VTABLE &&
                body_motion(board_physics, ADDR_BOARD_BODY_COUNT, 0, board, NULL) &&
                body_motion(rig_physics, ADDR_RIG_BODY_COUNT, ADDR_RIG_PELVIS_BODY, pelvis, spin)) {
                memcpy(s->velocity, offboard ? pelvis : board, 12);
                s->spin = sqrtf(spin[0] * spin[0] + spin[1] * spin[1] + spin[2] * spin[2]);
                s->has_velocity = 1;
            }
        }
    }
    uint64_t holder = u64_at(rig + ADDR_RIG_PHYSICS);
    uint64_t contacts = holder && readable(holder + ADDR_CONTACTS, 8, NULL, NULL) ? u64_at(holder + ADDR_CONTACTS) : 0;
    if (!contacts || !readable(contacts + ADDR_CONTACT_TOUCHING, RS_STEP_BODIES, NULL, NULL) ||
        !readable(contacts + ADDR_CONTACT_RECORDS, RS_STEP_BODIES * ADDR_CONTACT_RECORD_SIZE, NULL, NULL))
        return;
    for (int i = 0; i < RS_STEP_BODIES; i++) {
        const uint8_t *r = (const uint8_t *)(contacts + ADDR_CONTACT_RECORDS + i * ADDR_CONTACT_RECORD_SIZE);
        float ordinary, tracked, slide[3];
        memcpy(&ordinary, r + ADDR_CONTACT_PEAK, 4);
        memcpy(&tracked, r + ADDR_CONTACT_TRACKED_PEAK, 4);
        ordinary = speed(ordinary), tracked = speed(tracked);
        // The slide of the contact that set the peak: one near a tracked point keeps its own.
        memcpy(slide, r + ADDR_CONTACT_SLIDE + (tracked > ordinary ? ADDR_CONTACT_TRACKED : 0), 12);
        float length = sqrtf(slide[0] * slide[0] + slide[1] * slide[1] + slide[2] * slide[2]);
        s->bodies[i].touching = *(const volatile uint8_t *)(contacts + ADDR_CONTACT_TOUCHING + i) != 0;
        s->bodies[i].impact = ordinary > tracked ? ordinary : tracked;
        s->bodies[i].slide = isfinite(length) ? length : 0;
        s->bodies[i].vehicle = r[ADDR_CONTACT_HIT_VEHICLE] != 0;
        s->bodies[i].world = r[ADDR_CONTACT_HIT_KIND_11] || r[ADDR_CONTACT_HIT_KIND_5] || r[ADDR_CONTACT_HIT_WORLD];
        s->bodies[i].board = r[ADDR_CONTACT_HIT_BOARD] != 0;
    }
}

static void lock(void) {
    while (__sync_lock_test_and_set(&g_lock, 1))
        ;
}
static void unlock(void) { __sync_lock_release(&g_lock); }

// Before the native response, as ReSkate's listeners. Every rig that steps: only the local skater has a physics core
// (notes/re/multiplayer_00_plan.md); ReSkate also checks the published skater.
static volatile uint64_t g_core; // the local skater's core, as last seen stepping
uint64_t rs_physics_local_core(void) { return g_core; }

static void skeleton_hook(uint64_t rig, int wipeout, float dt) {
    uint64_t core = u64_at(rig + ADDR_RIG_CORE);
    if (core && core != g_core && readable(core, ADDR_CORE_RIG + 8, NULL, NULL) && u64_at(core + ADDR_CORE_RIG) == rig)
        g_core = core;
    if (g_wanted) {
        RsPhysicsStep step;
        read_step(rig, wipeout, dt, &step);
        lock();
        g_ring[(g_head + g_count) % MOST_STEPS] = step;
        if (g_count < MOST_STEPS)
            g_count++;
        else
            g_head = (g_head + 1) % MOST_STEPS;
        unlock();
    }
    ((skeleton_fn)g_detour.StubPtr)(rig, wipeout, dt);
}

void hook_physics_steps(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push rbx; sub rsp,0x188  (16 bytes, no RIP use)
    static const uint8_t displaced[16] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x48, 0x81, 0xec, 0x88, 0x01, 0x00, 0x00};
    install_logging_hook("physics_steps_hooks", "bail_skeleton", &g_detour, (void *)skeleton_hook, displaced, sizeof(displaced), &g_hooked);
}

size_t rs_physics_steps_take(RsPhysicsStep *out, size_t most) {
    g_wanted = 1;
    lock();
    size_t n = 0;
    for (; n < most && g_count; n++, g_count--, g_head = (g_head + 1) % MOST_STEPS)
        out[n] = g_ring[g_head];
    unlock();
    return n;
}

#else
void hook_physics_steps(void) {}
size_t rs_physics_steps_take(RsPhysicsStep *out, size_t most) { (void)out, (void)most; return 0; }
uint64_t rs_physics_local_core(void) { return 0; }
#endif
