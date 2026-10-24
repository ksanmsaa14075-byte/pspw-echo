// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

void hook_placements(void);
void update_placements(uint64_t client);

// For the session objects (features/multiplayer/session_objects.c). A placed object as the recipe has it: build-kit
// item hash (recipe word 0), position, rotation x,y,z,w.
typedef struct {
    uint32_t hash;
    float position[3], rotation[4];
} PlacementPose;
// Placement tick hook only (server thread, the game waits): one server create, the new entity or 0.
uint64_t placements_create(uint64_t manager, const PlacementPose *pose);
// Placement tick hook only: server delete of those entities (the ones still in the table). Returns how many went, -1
// when the table could not be read (try again).
int placements_delete(uint64_t manager, const uint64_t *entities, int count);
// Client tick: our spawned saved objects, which the layout then forgets (entity 0, no restore) without saving anything.
int placements_take_spawned(PlacementPose *poses, uint64_t *entities, int max);
// Client tick: the saved layout is restored again (after a session, its entities gone).
void placements_restore_again(void);
const char *placements_map(void); // the current map key ("bam"...), "" outside a known map
// 1 when the hooks and functions the session objects need are all in place.
int placements_live_sync(void);
