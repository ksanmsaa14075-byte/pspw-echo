// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "features/profile/placements.h"

#define RS_OBJECTS_MAGIC 'O'

// 1 from joining a session until its objects are out of the world again: placements.c then hands every edit here and
// neither saves nor restores anything.
int session_objects_owns_world(void);
// Client tick (placements.c drain): a confirmed build-kit recipe applied to `entity` outside our own creates.
void session_objects_local_applied(uint64_t entity, const PlacementPose *pose);
// Client tick: the table after an explicit delete message, read at `read_us` (sceKernelGetProcessTime).
void session_objects_local_live(const uint64_t *live, int count, uint64_t read_us);
void session_objects_tick(void);                    // client tick (update_placements)
// Placement tick hook, after the game's tick. ready: a level-ready placement message came for this manager.
void session_objects_server_tick(uint64_t manager, int ready);
void session_objects_receive(int slot, const uint8_t *data, size_t len); // pose_sync's receive loop
