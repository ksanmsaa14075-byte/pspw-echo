// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Film grain and vignette (ReSkate Extension/Rendering/local_graphics_controls.cpp; notes/re/world_post_processing.md).
 * Modes in menu.ini (`pp_grain`, `pp_vignette`): 0 the level's own, 1 off, 2 on. */
int rs_post_process_ready(void); /* the settings object and its three field records were found */
/* Client tick, game thread, every tick. */
void post_process_tick(void);

#ifdef __cplusplus
}
#endif
