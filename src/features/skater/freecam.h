// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Freecam (ReSkate SKATER > FREECAM), notes/re/skater_freecam.md. The menu only sets requests; the camera is taken, flown and given
// back from freecam_tick, on the game thread (client tick).
void freecam_tick(uint64_t client);

void rs_freecam_request(int on);    // takes effect on the next tick
int rs_freecam_requested(void);
// A plugin's camera (rows right / up / backward / position, orthonormal), shown instead of the flight while the Freecam is on;
// fov 0 keeps the camera's own. NULL stops it. 0 when the matrix is refused. Game thread.
int rs_freecam_pose(const float *m, float fov);
int rs_freecam_posed(void);
void rs_freecam_set_bumpers(int on); // reskate.camera.pad_flight: R1 / L1 for the height instead of R2 / L2
int rs_freecam_position(float out[3]); // where the freecam is (1), 0 when it is not ours
int rs_freecam_active(void);        // the plugin owns the FreeCamera (mode 1)
void rs_freecam_set_block_input(int on); // the game gets an idle pad while flying with the menu closed
int rs_freecam_block_input(void);
void rs_freecam_set_speed(float speed); // m/s, 0.6..1500
float rs_freecam_speed(void);
void rs_freecam_set_fov(float fov); // degrees 40..120; 0 = the game's own
float rs_freecam_fov(void);         // the chosen one (0 = the game's)
float rs_freecam_game_fov(void);    // the camera's own, read when Freecam took it (0 = unknown)
const char *rs_freecam_status(void);
// The view pose the game shows (rows right / up / backward / position), 0 if unavailable. Game thread only.
int rs_view_pose(uint64_t client, float *out);
// FOV in degrees of the camera that view comes from, 0 if unknown. Game thread only.
float rs_view_fov(uint64_t client);

#ifdef __cplusplus
}
#endif
