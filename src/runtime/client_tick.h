// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

extern volatile uint64_t g_client;
extern volatile uint64_t g_last_tick_us;
void hook_client_update(void);

// 1 while the game is in a level (client state 13, not the splash). The overlay menu opens only then: its pages call into the game.
extern volatile int g_world_ready;

// Performance HUD (perf_hud): the last second's client updates, timed around the game's update and this plugin's tick.
typedef struct {
    int valid;
    float updates;              // client updates a second
    float game_ms, game_max_ms; // the game's client update, average and longest
    float own_ms, own_max_ms;   // this plugin's tick (on_client_tick), average and longest
    float gap_max_ms;           // longest time from one update's start to the next
} RsPerf;
// Any thread. 0: perf_hud off or not measured yet.
int rs_perf(RsPerf *out);
