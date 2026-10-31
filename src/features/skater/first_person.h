// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* First person camera (ReSkate Extension/Skater/client_first_person.cpp, notes/re/skater_first_person.md).
 * The local camera controller is switched to its FreeCamera (mode 1) and that camera is placed at the skater's eyes
 * every client tick. Config key `first_person` (default 1) allows it; the menu toggle starts off each boot. */

/* Edited directly by the menu (any thread); read on the game thread. Percentages 0..100 as in ReSkate. */
typedef struct {
    float fov;                       /* degrees, 40..120; 0 keeps the camera's own */
    float offset[3];                 /* metres from the eyes: right, up, forward (-3..3) */
    float rotation[3];               /* degrees: pitch, yaw, roll (-180..180) */
    int stabilize, follow_flips;     /* "True first person": level horizon, filtered head */
    float smoothing, head_pitch, head_roll, bob;
    int board_only;                  /* "Third person on foot": the game camera while off the board */
    int hide_head;                   /* shrink the head joint of the drawn pose */
    int spring;                      /* spring arm: the camera lags behind the head */
    float up, down, left, right;     /* spring strength per direction of movement (lag time) */
} RsFirstPersonSettings;

typedef struct {
    int allowed;    /* config first_person=1 */
    int active;     /* the FreeCamera is ours */
    int skater;     /* a local skater pose was seen by the animation hook */
    unsigned mode;  /* controller mode last read */
    float game_fov; /* the camera's FOV before first person */
    char status[96];
} RsFirstPersonStatus;

RsFirstPersonSettings *rs_first_person_settings(void);
void rs_first_person_reset_settings(void);
void rs_first_person_save(void); /* menu.ini: only what changed is written; the menu calls it every frame the page is drawn */
int rs_first_person(void);
void rs_first_person_set(int on);
void rs_first_person_fill_status(RsFirstPersonStatus *out);

/* From the skater animation hook (multiplayer/probe.c), after the original, on the thread that ran it. */
void rs_first_person_on_animation(uint64_t component);
void rs_first_person_on_render(uint64_t holder); /* board_render_pose hook, after the original */
/* Physics thread, from the no_bail hook: the state the selector chose (504 is off the board). */
void rs_first_person_note_state(uint32_t state);
uint32_t rs_first_person_phys_state(void); /* the last of those states, any thread (the speed HUD reads it) */
int rs_first_person_on_foot(void); /* off the board (state 504) for 250 ms, debounced; the low camera uses it too */
/* Client tick, game thread, every tick. */
void rs_first_person_tick(uint64_t client);

#ifdef __cplusplus
}
#endif
