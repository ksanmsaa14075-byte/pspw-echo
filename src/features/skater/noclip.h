// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Checks the off-board layout, then hooks physics_update (cfg noclip_hooks). Safe to call again. */
void hook_noclip(void);
/* Client tick (game thread): builds the flight velocity from the view and the pad while armed. */
void noclip_tick(uint64_t client);

typedef struct {
    int hooked;     /* physics_update hook installed */
    int layout_ok;  /* off-board owner, substates and skeleton layout verified at install */
    int armed;      /* the menu switch (off at every boot) */
    float fly_speed;
    uint64_t physics_calls;
    uint64_t flight_steps;
    uint64_t core;     /* skater core the flight follows */
    uint32_t substate; /* 1 FollowGround, 2 FollowGroundSlide, 3 Falling, 4 other (ragdoll, animation) */
    char status[96];
} RsNoclipStatus;

void rs_noclip_fill_status(RsNoclipStatus *out);
void rs_noclip_set_armed(int on);
int rs_noclip_armed(void);
/* Armed with a fresh flight velocity: No Bail refuses wipeouts meanwhile (ReSkate's flight lease). */
int rs_noclip_flying(void);
void rs_noclip_set_fly_speed(float speed);
/* One-shot velocity added to the skater (never the board) at the next physics step, off-board only. */
void rs_skater_boost(float forward, float up);
/* Revert Boost (cfg revert_boost): the state the physics selector settled on (No Bail hook, physics thread); the turn is measured
 * and the landing judged in this file's physics hooks. */
void rs_revert_boost_note_state(uint64_t selector, uint32_t chosen);

#ifdef __cplusplus
}
#endif
