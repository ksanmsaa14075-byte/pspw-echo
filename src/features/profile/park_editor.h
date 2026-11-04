// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

// BUILD > PARK EDITOR (park_editor=1): ReSkate's Extension/Objects/ParkEditor, first stage. Edits the saved objects of the
// current map from the controller: select, move, rotate, snap, duplicate at the skater, delete, undo. Each edit is a server
// delete then a server create of the object (placements_edit), not ReSkate's native move. Offline only.

enum {
    PARK_EDIT_SELECT,    // id
    PARK_EDIT_NEAREST,   // the object nearest the skater
    PARK_EDIT_CYCLE,     // a: +1 / -1, next / previous by distance
    PARK_EDIT_MOVE,      // a, b, c: forward, right (skater-relative), up, metres
    PARK_EDIT_ROTATE,    // a: degrees about world up
    PARK_EDIT_SNAP,      // a: grid (m), b: angle step (degrees)
    PARK_EDIT_DUPLICATE, // a copy of the selected object at the skater's feet
    PARK_EDIT_DELETE,
    PARK_EDIT_UNDO,
    PARK_EDIT_SET_SAVE,  // a: radius (m) around the selected object; saved in memory, relative to it
    PARK_EDIT_SET_PLACE, // the saved set, its anchor at the skater's feet, one object per tick
};

#define PARK_EDITOR_ROWS 48
typedef struct {
    uint64_t id;
    char item[80];
    float position[3], yaw, distance;
    int spawned;
} ParkEditorRow;
typedef struct {
    int available, busy, undo_count, set_count;
    int count, total; // rows shown (nearest first), objects on the map
    char map[16], status[128];
    uint64_t selected;
    ParkEditorRow selection; // valid when selected
    ParkEditorRow rows[PARK_EDITOR_ROWS];
} ParkEditorView;

// Any thread (menu). The client tick refreshes the view while the page keeps asking for it.
void park_editor_view(ParkEditorView *out);
void park_editor_request(int op, uint64_t id, float a, float b, float c);
void park_editor_tick(void); // client tick
