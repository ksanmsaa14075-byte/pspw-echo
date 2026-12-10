// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* skate.'s bottom left HUD (the d-pad, and the score HUD there during a line), hidden for reskate.hud.corner.
 * notes/re/ui_hud_corner.md */
/* Game thread, every client tick while a plugin asks or something of ours is left: hides the corner while `hidden`,
 * gives the game's own back after. 1 once nothing of ours holds it. */
int rs_hud_corner_tick(int hidden);
/* Any thread, from the UI model write hook (score_hud.c): the value to write instead (a held score HUD field). */
const void *rs_hud_corner_write(uint64_t handle, const void *value);

#ifdef __cplusplus
}
#endif
