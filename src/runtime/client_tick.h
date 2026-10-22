// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

extern volatile uint64_t g_client;
void hook_client_update(void);

// 1 while the game is in a level (client state 13, not the splash). The overlay menu opens only then: its pages call into the game.
extern volatile int g_world_ready;
