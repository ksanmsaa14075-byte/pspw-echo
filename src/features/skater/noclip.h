// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Checks the off-board layout, then hooks physics_update (cfg noclip_hooks). Safe to call again. */
void hook_noclip(void);

typedef struct {
    int hooked;     /* physics_update hook installed */
    int layout_ok;  /* off-board owner, substates and skeleton layout verified at install */
    int armed;      /* cfg noclip */
    float fly_speed;
    uint64_t physics_calls;
    uint64_t flight_steps;
    uint64_t core;     /* skater core the flight follows */
    uint32_t substate; /* 1 FollowGround, 2 FollowGroundSlide, 3 Falling, 4 other (ragdoll, animation) */
    char status[96];
} RsNoclipStatus;

void rs_noclip_fill_status(RsNoclipStatus *out);
void rs_noclip_set_armed(int on);
void rs_noclip_set_fly_speed(float speed);
/* Raw pad (sticks and triggers 0..255, l3 pressed) while the menu is closed. Any thread. */
void rs_noclip_set_pad(int lx, int ly, int l2, int r2, int l3);
/* One-shot velocity added to the skater (never the board) at the next physics step, off-board only. */
void rs_skater_boost(float forward, float up);

#ifdef __cplusplus
}
#endif
