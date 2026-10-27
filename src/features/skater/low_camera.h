// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// "Low camera" (config low_camera): a chase camera low behind the board and the feet, through the FreeCamera the way first
// person drives it. notes/re/skater_low_camera.md
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Client tick, after rs_first_person_tick: takes, places and gives back the camera. Game thread only.
void low_camera_tick(uint64_t client);

#ifdef __cplusplus
}
#endif
