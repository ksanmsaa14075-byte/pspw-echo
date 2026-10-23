// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Client tick (game thread): applies cfg "fps60" when it changed (patch + live flip rate). */
void fps60_tick(void);
/* 1: 60 Hz flip rate applied, 0: the game's own, -1: refused (bytes or swap chain mismatch, see the log). */
int fps60_state(void);
/* Render scale (GameRenderSettings.ResolutionScale) held from the client tick: 0.5..1, anything else = the game's own. */
void fps60_set_render_scale(float scale);
float fps60_render_scale(void); /* the value in place, 0 until read */

#ifdef __cplusplus
}
#endif
