// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Skater API: what the SKATER page drives, in one place. Setters only store (any thread); the game is touched from
 * the existing hooks (no_bail.c, noclip.c) or from rs_skater_tick on the game thread. notes/re/skater_api.md */

/* No Bail (needs no_bail_hooks): the physics state selector never picks wipeout. */
int rs_skater_no_bail_ready(void);
int rs_skater_no_bail(void);
void rs_skater_set_no_bail(int on);

/* Noclip (needs noclip_hooks): off-board character flight; speed in m/s. */
int rs_skater_noclip_ready(void);
int rs_skater_noclip(void);
void rs_skater_set_noclip(int on);
float rs_skater_fly_speed(void);
void rs_skater_set_fly_speed(float speed);

/* Game speed: SimulationTime.TimeScale, slow motion only (0.1..1; 1 gives the game its own value back). */
float rs_skater_game_speed(void);
void rs_skater_set_game_speed(float speed);

/* SimulationTimeSettings as last read on the game thread (ready 0: not found yet). */
typedef struct {
    int ready;
    float time_scale, max_sim_fps;
    uint32_t sim_rate; /* ForceSimRate, simulation steps per second */
} RsSimTime;
void rs_skater_sim_time(RsSimTime *out);

/* Boosts while off the board: added once to the velocity (forward along the skater, up in the world), 1..100 / 1..60 m/s as the menu. */
void rs_skater_boost_now(float forward, float up);

/* Hide HUD: RimeSettings.DrawEnable off (ReSkate set_game_ui_hidden, UISettings +0x4e). The game's own value comes back when it is shown again. */
int rs_skater_hud_ready(void);
int rs_skater_hud_hidden(void);
void rs_skater_set_hud_hidden(int hidden);

/* Teleport (needs the teleport_request site): the game's TeleportManager, as ReSkate's teleport_local_skater. The request waits on
 * the game thread until the manager is idle (5 s, then dropped). rs_skater_teleport keeps the skater's current heading;
 * rs_skater_teleport_heading gives one, in radians about world up, 0 faces +Z. Pending until the manager is idle again. */
int rs_skater_teleport_ready(void);
int rs_skater_teleport(float x, float y, float z);
int rs_skater_teleport_heading(float x, float y, float z, float heading);
int rs_skater_teleport_pending(void);
/* The local skater's position (x, y, z), read on the last game tick. 0 outside a level or without the site. */
int rs_skater_position(float out[3]);
/* The same tick's whole transform (16 floats: right, up, forward, translation), for the jump read-out. */
int rs_skater_transform(float out[16]);
/* Practice markers: RS_MARKER_SLOTS per map (the level the game reports), kept in /data/OrbiSkate/markers.txt; one slot is selected.
 * A marker needs a level (rs_skater_map() is "" outside one). rs_skater_marker returns 1 and fills out (may be NULL) if the slot is set. */
#define RS_MARKER_SLOTS 5
const char *rs_skater_map(void);
int rs_skater_marker(int slot, float out[3]);
void rs_skater_marker_set(int slot, const float at[3]);
void rs_skater_marker_clear(int slot);
int rs_skater_marker_slot(void);
void rs_skater_marker_select(int slot);
/* The saved spot (SANDBOX > TELEPORT), the selected marker of the current map, and the teleport to it. */
void rs_skater_spot_set(const float at[3]);
int rs_skater_spot(float out[3]);
int rs_skater_go_to_spot(void);
/* The physics state the selector chose (No Bail hook): a bail arms the return to the spot when return_after_bail is on. */
void rs_skater_note_bail(uint32_t next, int dismounting);
/* Teleport to where the freecam is and give the camera back (ReSkate tp_to_freecam); 0 if the freecam is not flying. */
int rs_skater_teleport_to_freecam(void);

/* Client tick, game thread: every tick sends a waiting teleport; every maintenance period reads the clock settings. */
void rs_skater_teleport_tick(void);
void rs_skater_tick(void);

#ifdef __cplusplus
}
#endif
