// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Speed and air HUD (speed_hud, SANDBOX > MAP & HUD), drawn by the overlay with the menu closed. */
/* Client tick, game thread, every tick, after rs_skater_teleport_tick (it reads the position of this tick). */
void rs_speed_hud_tick(void);
/* Any thread: horizontal speed (m/s), the current or last jump's air time (s) and height above its takeoff (m). 0: off or no skater. */
int rs_speed_hud(float *speed, float *air, float *height);
/* The last jump of 0.25 s or more (ReSkate Trainer jump read-out): speeds in m/s, angle, spin and flip in degrees, lengths in m. 0: none yet. */
typedef struct {
    int serial;
    float takeoff_speed, takeoff_angle, air, height, distance, drop, landing_speed, spin, flip, best_distance;
} RsJump;
int rs_speed_hud_jump(RsJump *out);

#ifdef __cplusplus
}
#endif
