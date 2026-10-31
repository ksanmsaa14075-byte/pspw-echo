// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Speed and air HUD (speed_hud, SANDBOX > MAP & HUD), drawn by the overlay with the menu closed. */
/* Client tick, game thread, every tick, after rs_skater_teleport_tick (it reads the position of this tick). */
void rs_speed_hud_tick(void);
/* Any thread: horizontal speed (m/s), the current or last jump's air time (s) and height above its takeoff (m). 0: off or no skater. */
int rs_speed_hud(float *speed, float *air, float *height);

#ifdef __cplusplus
}
#endif
