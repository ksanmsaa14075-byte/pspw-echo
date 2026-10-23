// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Score HUD, bails and trick feed (Hall of Meat's inputs), for the SKATER page. notes/re/skater_score_hud.md */

/* ScoringHUDViewModel as last read on the game thread (score_hud=1). ready 0: no model bound (menu, loading, schema differs). */
typedef struct {
    int ready, action, slam;
    float line_score, multiplier;
    char header[48], descriptor[48];
    uint32_t sequence_state;
    /* Trick watch (ReSkate trick_watch.cpp): tricks landed / broken by a slam or a wipeout since boot, the last one's
     * points at the multiplier it raised the line to. */
    uint32_t landed, broken;
    float last_points, last_multiplier;
} RsScoreHud;
void rs_score_hud(RsScoreHud *out);

/* Bails seen by the physics state selector (no_bail_hooks), and the game's own slam scores from the HUD. */
typedef struct {
    uint32_t bails;
    int in_bail;
    float last_seconds, longest_seconds;
    float last_slam, best_slam;
} RsBailStats;
void rs_bail_stats(RsBailStats *out);
void rs_bail_reset(void);
/* Physics thread, from the no_bail hook: the state the selector left and the one it chose. */
void rs_bail_note_state(uint32_t current, uint32_t chosen);

/* Trick feed (trick_feed_hooks to hook, trick_feed to read): the score HUD's trick list as the game writes it.
 * kind: 'n' name, 's' side, 'l' landing, 'b' body spin, 'r' board spin, 'k' stance, 'm' modifier. */
typedef struct {
    char kind;
    char text[39];
} RsTrickNote;
/* Copies the newest notes first; returns how many. */
int rs_trick_feed(RsTrickNote *out, int max);
int rs_trick_feed_hooked(void);
void hook_trick_feed(void);

/* Every client tick, game thread. */
void rs_score_hud_tick(void);

#ifdef __cplusplus
}
#endif
