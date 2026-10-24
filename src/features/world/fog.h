// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Fog controls (ReSkate Extension/World/local_world_controls + local_atmosphere_controls, the fog part; notes/re/world_fog.md).
 * Config key `fog` (default 0) allows the three vtable slot swaps that track the live FogComponents. */

/* Edited directly by the menu (any thread); read on the game thread. Kept for the session only. */
typedef struct {
    int mode;       /* 0 the level's fog, 1 off, 2 on (ReSkate `fog` -1 / 0 / 1) */
    float distance; /* fog distances times this, 1 = the level's (ReSkate `fog_distance`, 0.1..5) */
    int color;      /* override the fog colour (Fog.FogColorEnable + Fog.FogColor) */
    float rgb[3];   /* 0..1, times 2500 in game units as ReSkate's colour picker */
} RsFogSettings;

typedef struct {
    int hooked;              /* the slot swaps are in place */
    unsigned tracked, live;  /* FogComponents seen / registered with the renderer */
    unsigned failed;         /* changes the game did not take, since boot */
} RsFogStatus;

RsFogSettings *rs_fog_settings(void);
void rs_fog_save(void); /* menu thread: keeps the settings in menu.ini (only the changed ones are written) */
void rs_fog_fill_status(RsFogStatus *out);
/* Client tick, game thread, every tick. */
void fog_tick(void);

#ifdef __cplusplus
}
#endif
