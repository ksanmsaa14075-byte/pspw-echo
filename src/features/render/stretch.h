// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Stretched resolution (notes/re/render_stretch.md). Modes in menu.ini (`stretch_aspect`): 0 the game's 16:9, 1 4:3,
 * 2 5:4, 3 16:10. Views read it when they are made or the display settings change: it applies at the next map load. */
#define RS_STRETCH_MODES 4
void hook_stretch(void); /* plugin_load */
void rs_stretch_set(int mode);
int rs_stretch_mode(void);
int rs_stretch_hooked(void);

#ifdef __cplusplus
}
#endif
