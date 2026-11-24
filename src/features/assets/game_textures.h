// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

// The loading-screen pictures of the five official maps, read from the game's own files (Isle of Grom, San Vansterdam, Stadium 1,
// Stadium 2, Super Ultra Mega Resort, in the order of the Map tab), cut to RS_MAP_PICTURE_W x RS_MAP_PICTURE_H.
#define RS_MAP_PICTURES 5
#define RS_MAP_PICTURE_W 320
#define RS_MAP_PICTURE_H 190

// Starts the reader on its own thread; returns at once (game_texture_probe).
void game_textures_start(void);
// Copies picture `index` (R in the lowest byte, alpha 255) into `out` (RS_MAP_PICTURE_W * RS_MAP_PICTURE_H); 0 until it is read.
int game_map_picture(int index, uint32_t *out);
// 1 once the custom maps' own pictures are written (/data/OrbiSkate/maps/<destination id>.png), after the official ones.
int game_custom_pictures_done(void);

// Diagnostic hooks on the loading screen's update and row-finder functions (load_screen_probe): log only.
void load_screen_probe_start(void);
void load_screen_set_destination(const char *lm); // the level being loaded, from the client tick
