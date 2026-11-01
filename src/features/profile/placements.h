// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

#include "features/profile/save_db.h"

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

// BUILD > SAVED OBJECTS (ReSkate skate_menu_world.cpp saved_objects). Any thread: a copy of the current map's layout,
// refreshed by the client tick while it is asked for (so the first calls may return 0). state: 0 saved only, 1 in the
// level, 2 being placed.
#define PLACEMENTS_MAX_ROWS 256
typedef struct {
    uint64_t id;
    char item[80];
    float position[3];
    int state;
} PlacementRow;
int placements_rows(PlacementRow *out, int max);
// Any thread: asks the client tick to place a saved object again (only if not in the level) or to delete it from the
// level and the save. Returns 0 while an earlier request is still pending.
#define PLACEMENTS_PLACE_AGAIN 1
#define PLACEMENTS_DELETE 2
int placements_request(uint64_t id, int op);
// Park editor (features/profile/park_editor.c), client tick only. Replaces saved object `id` in the world and the layout:
// server delete of its entity, then a server create of `object`, both from the placement tick. object NULL deletes it;
// an id not in the layout adds the object (id 0 gives it a new one). Returns the object's id, 0 if refused (an edit or a
// restore in flight, an online session, no ready level, an item not installed).
uint64_t placements_edit(uint64_t id, const SaveDbPlacedObject *object);
int placements_edit_busy(void);
// Copies the current map's layout and each object's entity (0 when not in the world). -1 outside a known map.
int placements_layout(SaveDbPlacedObject *out, uint64_t *entities, int max);
