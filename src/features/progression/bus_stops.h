// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

void hook_bus_stops(void);
void unlock_bus_stops(void);

// Authored stop numbers (1-50, 63-68). World: 0 San Vansterdam, 1 Isle of Grom, 2 Mega Resort, -1 not a stop.
int bus_stop_world(int number);
// Saved state: 0 hidden, 1 locked (visible), 2 unlocked (ReSkate's progression busstop states).
int bus_stop_state(int number);
void set_bus_stop_state(int number, int state);
// Unlocks every stop; returns how many were not unlocked yet.
int unlock_all_bus_stops(void);
