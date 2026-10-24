// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Hooks the SubWorldReference constructor and destructor (cfg time_of_day_hooks, pass-through: they only record the
   level's time-of-day layers). Plugin load. */
void hook_time_of_day(void);
/* Client tick (game thread): sends the load / unload events that make the chosen time of day the only one. */
void time_of_day_tick(void);

/* 0 Default (the level's own), 1 Morning, 2 Noon, 3 Afternoon, 4 Evening, 5 Night, 6 Weather day, 7 Weather night. */
int rs_time_of_day(void);
void rs_time_of_day_set(int choice); /* any thread: the client tick applies it */
/* In a level, hooks on, and all seven time layers of the level seen. */
int rs_time_of_day_available(void);
/* What the last tick did ("Loaded", "Loading...", "Waiting for the old time of day", ...). */
const char *rs_time_of_day_status(void);

#ifdef __cplusplus
}
#endif
