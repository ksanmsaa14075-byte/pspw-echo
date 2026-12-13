// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/* Points the game's AIO read and pread imports at byte counters (cfg io_profile, pass-through). Plugin load. */
void hook_io_profile(void);
/* Client tick: at each level's end of load, logs what the load read and its most-read files. */
void io_profile_tick(void);
