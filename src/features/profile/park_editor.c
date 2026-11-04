// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/profile/park_editor.h"
#include "features/skater/skater_api.h"

#include <math.h>

// ReSkate park_editor_runtime/operations/selection, reduced: the editor's document is the placements layout itself
// (placements.c), every operation one placements_edit, the history the pose before each edit. No world pick (ReSkate
// world_pick.cpp casts a ray from the mouse): the controller selects by distance from the skater instead.

#define RS_UNDO 32
#define RS_VIEW_US 500000u // the view is refreshed while the menu asked for it within this time

static volatile int g_lock;
static volatile uint64_t g_view_wanted;
static ParkEditorView g_view; // under g_lock
static struct {
    int pending, op;
    uint64_t id;
    float value[3];
} g_request; // under g_lock

// Client tick only.
static uint64_t g_selected;
static struct {
    uint64_t id;
    int had; // 0: the object did not exist before (undo deletes it)
    SaveDbPlacedObject before;
} g_undo[RS_UNDO];
static int g_undo_count;
// The saved set (in memory, one slot; ponytail: lost at restart, a file per named set when wanted) and its placement queue.
static SaveDbPlacedObject g_set[SAVE_DB_MAX_PLACED_PER_MAP];
static int g_set_count, g_set_next; // g_set_next < g_set_count: objects still to place
static float g_set_at[3];
static char g_status[128];

static void lock(void) {
    while (__sync_lock_test_and_set(&g_lock, 1))
        ;
}
static void unlock(void) { __sync_lock_release(&g_lock); }

void park_editor_view(ParkEditorView *out) {
    g_view_wanted = sceKernelGetProcessTime();
    lock();
    *out = g_view;
    unlock();
}

void park_editor_request(int op, uint64_t id, float a, float b, float c) {
    lock();
    g_request.pending = 1;
    g_request.op = op;
    g_request.id = id;
    g_request.value[0] = a, g_request.value[1] = b, g_request.value[2] = c;
    unlock();
}

// Heading about world up (radians, 0 faces +Z) of a quaternion x,y,z,w: where it turns +Z.
static float yaw_of(const float *q) {
    float fx = 2 * (q[0] * q[2] + q[3] * q[1]), fz = 1 - 2 * (q[0] * q[0] + q[1] * q[1]);
    return atan2f(fx, fz);
}
// q = yaw(angle) * q, normalized (any tilt kept).
static void turn(float *q, float angle) {
    float s = sinf(angle * .5f), c = cosf(angle * .5f), x = q[0], y = q[1], z = q[2], w = q[3];
    q[0] = c * x + s * z;
    q[1] = c * y + s * w;
    q[2] = c * z - s * x;
    q[3] = c * w - s * y;
    float n = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (int i = 0; i < 4; i++)
        q[i] /= n;
}
static float snap(float v, float step) { return step > 0 ? roundf(v / step) * step : v; }

// The skater's forward and right on the ground (world +Z / +X without a skater root).
static void skater_axes(float forward[3], float right[3]) {
    float m[16];
    forward[0] = forward[1] = right[1] = right[2] = 0, forward[2] = right[0] = 1;
    if (!pose_sync_local_root(m))
        return;
    float fl = sqrtf(m[8] * m[8] + m[10] * m[10]), rl = sqrtf(m[0] * m[0] + m[2] * m[2]);
    if (fl > .1f && rl > .1f) { // rows right, up, back, position
        forward[0] = -m[8] / fl, forward[2] = -m[10] / fl;
        right[0] = m[0] / rl, right[2] = m[2] / rl;
    }
}

static void status(const char *text) { snprintf(g_status, sizeof(g_status), "%s", text); }

// One placements_edit; recorded in the history unless it is an undo.
static int edit(uint64_t id, const SaveDbPlacedObject *before, const SaveDbPlacedObject *after, int record) {
    uint64_t done = placements_edit(id, after);
    if (!done) {
        status("Refused: wait for the level, a restore or the last edit (offline only).");
        return 0;
    }
    if (record) {
        if (g_undo_count == RS_UNDO)
            memmove(&g_undo[0], &g_undo[1], sizeof(g_undo[0]) * (RS_UNDO - 1)), g_undo_count--;
        g_undo[g_undo_count].id = done;
        g_undo[g_undo_count].had = before != NULL;
        if (before)
            g_undo[g_undo_count].before = *before;
        g_undo_count++;
    }
    if (after)
        g_selected = done;
    status(record ? "Edit sent." : "Undo sent.");
    return 1;
}

// A set is the selected object and every object within `radius` of it, stored relative to the selected one (the anchor).
static void set_save(const SaveDbPlacedObject *layout, int sel, int n, float radius) {
    g_set_count = g_set_next = 0;
    for (int i = 0; i < n; i++) {
        float d = 0;
        for (int k = 0; k < 3; k++)
            d += (layout[i].position[k] - layout[sel].position[k]) * (layout[i].position[k] - layout[sel].position[k]);
        if (sqrtf(d) > radius)
            continue;
        g_set[g_set_count] = layout[i];
        for (int k = 0; k < 3; k++)
            g_set[g_set_count].position[k] -= layout[sel].position[k];
        g_set_count++;
    }
    char t[64];
    snprintf(t, sizeof(t), "Set saved: %d object(s).", g_set_count);
    status(t);
}

// One object of the set per call: placements_edit takes one edit at a time, so the queue waits for the previous one.
static void set_place_step(void) {
    if (g_set_next >= g_set_count || placements_edit_busy())
        return;
    SaveDbPlacedObject o = g_set[g_set_next];
    for (int k = 0; k < 3; k++)
        o.position[k] += g_set_at[k];
    if (edit(0, NULL, &o, 1))
        g_set_next++;
    else
        g_set_next = g_set_count; // refused (wrong map, restore running): drop the rest
}

static void undo(const SaveDbPlacedObject *layout, int n) {
    if (!g_undo_count) {
        status("Nothing to undo.");
        return;
    }
    int u = g_undo_count - 1, found = 0;
    for (int i = 0; i < n && !found; i++)
        found = layout[i].id == g_undo[u].id;
    if (!g_undo[u].had && !found)
        g_undo_count--; // the object it placed is already gone
    else if (edit(g_undo[u].id, NULL, g_undo[u].had ? &g_undo[u].before : NULL, 0))
        g_undo_count--;
}

static int by_distance(const void *a, const void *b) {
    float x = ((const ParkEditorRow *)a)->distance, y = ((const ParkEditorRow *)b)->distance;
    return x < y ? -1 : x > y;
}

void park_editor_tick(void) {
    static SaveDbPlacedObject layout[SAVE_DB_MAX_PLACED_PER_MAP];
    static uint64_t entities[SAVE_DB_MAX_PLACED_PER_MAP];
    static ParkEditorRow rows[SAVE_DB_MAX_PLACED_PER_MAP];
    if (!cfg_enabled("park_editor"))
        return;
    int request, op;
    uint64_t id;
    float v[3];
    lock();
    request = g_request.pending, op = g_request.op, id = g_request.id;
    memcpy(v, g_request.value, sizeof(v));
    g_request.pending = 0;
    unlock();
    set_place_step();
    if (!request && sceKernelGetProcessTime() - g_view_wanted > RS_VIEW_US)
        return;
    int n = placements_layout(layout, entities, SAVE_DB_MAX_PLACED_PER_MAP);
    float here[3] = {0};
    int have_here = rs_skater_position(here), sel = -1, at = -1;
    for (int i = 0; i < n; i++) {
        ParkEditorRow *r = &rows[i];
        r->id = layout[i].id;
        snprintf(r->item, sizeof(r->item), "%s", layout[i].item);
        memcpy(r->position, layout[i].position, sizeof(r->position));
        r->yaw = yaw_of(layout[i].rotation) * 57.29578f;
        r->spawned = entities[i] != 0;
        float d = 0;
        for (int k = 0; k < 3; k++)
            d += (r->position[k] - here[k]) * (r->position[k] - here[k]);
        r->distance = have_here ? sqrtf(d) : 0;
        if (layout[i].id == g_selected)
            sel = i;
    }
    if (n > 0)
        qsort(rows, (size_t)n, sizeof(rows[0]), by_distance);
    for (int i = 0; i < n && at < 0; i++)
        if (rows[i].id == g_selected)
            at = i;
    if (n >= 0 && sel < 0 && !placements_edit_busy())
        g_selected = 0;
    if (request && n >= 0) {
        switch (op) {
        case PARK_EDIT_SELECT:
            g_selected = id;
            break;
        case PARK_EDIT_NEAREST:
            g_selected = n ? rows[0].id : 0;
            break;
        case PARK_EDIT_CYCLE:
            if (n)
                g_selected = rows[at < 0 ? 0 : (at + (v[0] < 0 ? n - 1 : 1)) % n].id;
            break;
        case PARK_EDIT_SET_SAVE:
            if (sel < 0)
                status("Select an object first.");
            else
                set_save(layout, sel, n, v[0]);
            break;
        case PARK_EDIT_SET_PLACE:
            if (!g_set_count || !have_here)
                status(g_set_count ? "No skater position." : "No saved set.");
            else {
                memcpy(g_set_at, here, sizeof(here));
                g_set_next = 0;
                status("Placing the set...");
            }
            break;
        case PARK_EDIT_UNDO:
            undo(layout, n);
            break;
        default: {
            if (sel < 0) {
                status("Select an object first.");
                break;
            }
            SaveDbPlacedObject before = layout[sel], after = before;
            if (op == PARK_EDIT_DELETE) {
                edit(before.id, &before, NULL, 1);
                break;
            }
            if (op == PARK_EDIT_DUPLICATE) {
                if (!have_here) {
                    status("No skater position.");
                    break;
                }
                memcpy(after.position, here, sizeof(here));
                edit(0, NULL, &after, 1);
                break;
            }
            if (op == PARK_EDIT_MOVE) {
                float f[3], r[3];
                skater_axes(f, r);
                for (int k = 0; k < 3; k++)
                    after.position[k] += f[k] * v[0] + r[k] * v[1];
                after.position[1] += v[2];
            } else if (op == PARK_EDIT_ROTATE) {
                turn(after.rotation, v[0] * 0.01745329f);
            } else if (op == PARK_EDIT_SNAP) {
                for (int k = 0; k < 3; k++)
                    after.position[k] = snap(after.position[k], v[0]);
                float yaw = yaw_of(after.rotation);
                turn(after.rotation, snap(yaw, v[1] * 0.01745329f) - yaw);
            }
            edit(before.id, &before, &after, 1);
            break;
        }
        }
        rs_log("OrbiSkate: [+%lu ms] park editor: op %d, selected %llu: %s", elapsed_ms(), op, (unsigned long long)g_selected,
               g_status);
    }
    lock();
    g_view.available = n >= 0;
    g_view.busy = placements_edit_busy();
    g_view.undo_count = g_undo_count;
    g_view.set_count = g_set_count;
    g_view.total = n < 0 ? 0 : n;
    g_view.count = n < 0 ? 0 : n < PARK_EDITOR_ROWS ? n : PARK_EDITOR_ROWS;
    snprintf(g_view.map, sizeof(g_view.map), "%s", placements_map());
    memcpy(g_view.status, g_status, sizeof(g_view.status));
    g_view.selected = 0;
    if (g_view.count)
        memcpy(g_view.rows, rows, (size_t)g_view.count * sizeof(rows[0]));
    for (int i = 0; i < n; i++)
        if (rows[i].id == g_selected) {
            g_view.selection = rows[i];
            g_view.selected = g_selected;
        }
    unlock();
}
