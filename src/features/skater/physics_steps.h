// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// One physics step of the skater, as ReSkate's skater_physics::read_step reads it (plugins' physics_step event).
// Body 0 is the board's root and never a hit; bodies 1..23 follow skater_body::names.
#define RS_STEP_BODIES 24
typedef struct {
    double at; // ms, the plugin clock (reskate.time.now)
    float seconds;
    uint32_t state;
    uint8_t wipeout, airborne, has_state, has_ragdoll, ragdoll, has_velocity;
    float velocity[3], spin;
    struct {
        float impact, slide;
        uint8_t touching, board, vehicle, world;
    } bodies[RS_STEP_BODIES];
} RsPhysicsStep;

void hook_physics_steps(void); // cfg physics_steps_hooks
// Client tick: the steps since the last call (oldest first), at most `most`. The first call starts the recording.
size_t rs_physics_steps_take(RsPhysicsStep *out, size_t most);
// The local skater's physics core, as last seen stepping (0 before); may be stale: check its vtable before use.
uint64_t rs_physics_local_core(void);

#ifdef __cplusplus
}
#endif
