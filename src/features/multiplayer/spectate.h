// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Spectate a session player (ReSkate Extension/Multiplayer/Hud/follow_camera.cpp), through the Freecam's camera.
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Client tick, before freecam_tick: measures how the game's camera frames the local skater.
void spectate_observe(uint64_t client);
// Menu: follow `slot` (-1 stops); takes / gives back the Freecam camera.
void spectate_request(int slot);
int spectate_slot(void); // -1 none
// freecam_tick, while spectating: the camera matrix (rows right, up, back, position) and FOV for this tick; 0 once the peer is gone.
int spectate_frame(float m[16], float *fov);

#ifdef __cplusplus
}
#endif
