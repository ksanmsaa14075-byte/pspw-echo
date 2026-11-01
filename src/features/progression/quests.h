// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

void sync_quests(uint64_t client);
// The main missions kept by local_quests (0 on a game version without them).
int quest_ids(const char *const **out);
// Saves a mission as done (5) or not done (0) and applies it to the loaded quest on the next tick. 0 if refused.
int quest_set_saved(const char *id, int state);
