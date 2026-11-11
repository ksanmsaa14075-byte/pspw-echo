// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/profile/park_editor.h"
#include "features/skater/freecam.h"
#include "features/skater/skater_api.h"

#include <math.h>

// ReSkate park_editor_runtime/operations/selection, reduced: the editor's document is the placements layout itself
// (placements.c), every operation one placements_edit, the history the pose before each edit. No world pick (ReSkate
// world_pick.cpp casts a physics ray from the mouse): the controller selects by distance from the skater, or by the view's
// centre ray against the objects' origins (PARK_EDIT_PICK; a physics ray needs addresses not found yet).

#define RS_UNDO 32
#define RS_VIEW_US 500000u // the view is refreshed while the menu asked for it within this time
#define RS_SETS_DIR "/data/OrbiSkate/object_sets"
#define RS_SET_MAGIC "OrbiSkateSet 1"
#define RS_PICK_TAN 0.07f // pick cone: tan of its half angle (about 4 degrees) ...
#define RS_PICK_MIN 0.75f // ... but never narrower than this many metres
#define RS_PICK_RANGE 200.0f

static volatile int g_lock;
static volatile uint64_t g_view_wanted;
static ParkEditorView g_view; // under g_lock
static struct {
    int pending, op;
    uint64_t id;
    float value[3];
    char name[PARK_EDITOR_SET_NAME];
} g_request; // under g_lock

// Client tick only.
static uint64_t g_selected;
static struct {
    uint64_t id;
    int had; // 0: the object did not exist before (undo deletes it)
    SaveDbPlacedObject before;
} g_undo[RS_UNDO];
static int g_undo_count;
// The set in memory (one slot; a named one is also a file under RS_SETS_DIR) and its placement queue.
static SaveDbPlacedObject g_set[SAVE_DB_MAX_PLACED_PER_MAP];
static int g_set_count, g_set_next; // g_set_next < g_set_count: objects still to place
static char g_set_name[PARK_EDITOR_SET_NAME];                    // file the set in memory belongs to, "" = none
static char g_set_names[PARK_EDITOR_SETS][PARK_EDITOR_SET_NAME]; // the folder, sorted
static int g_set_names_count, g_set_names_stale = 1;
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

static void request(int op, uint64_t id, float a, float b, float c, const char *name) {
    lock();
    g_request.pending = 1;
    g_request.op = op;
    g_request.id = id;
    g_request.value[0] = a, g_request.value[1] = b, g_request.value[2] = c;
    snprintf(g_request.name, sizeof(g_request.name), "%s", name ? name : "");
    unlock();
}
void park_editor_request(int op, uint64_t id, float a, float b, float c) { request(op, id, a, b, c, NULL); }
void park_editor_request_set(int op, const char *name, float a) { request(op, 0, a, 0, 0, name); }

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

// ---- Named sets: /data/OrbiSkate/object_sets/<name>.set, text: the magic line, then one object per line
// "item x y z qx qy qz qw" (position relative to the anchor, the selected object when saved). Any map can place any set.

static int name_ok(const char *n) {
    size_t len = strlen(n);
    if (!len || len >= PARK_EDITOR_SET_NAME || n[0] == ' ' || n[len - 1] == ' ')
        return 0;
    for (; *n; n++)
        if (!((*n >= 'a' && *n <= 'z') || (*n >= 'A' && *n <= 'Z') || (*n >= '0' && *n <= '9') || *n == ' ' || *n == '_' ||
              *n == '-'))
            return 0;
    return 1;
}
static void set_path(char *out, size_t cap, const char *name, const char *ext) {
    snprintf(out, cap, RS_SETS_DIR "/%s%s", name, ext);
}

static int by_name(const void *a, const void *b) { return strcasecmp((const char *)a, (const char *)b); }

// The folder, read with sceKernelGetdents (FreeBSD dirent, as music.c).
static void sets_scan(void) {
    g_set_names_count = 0;
    g_set_names_stale = 0;
    int fd = sceKernelOpen(RS_SETS_DIR, 0x20000 /* O_DIRECTORY */, 0);
    if (fd < 0)
        return;
    char buf[4096];
    int got;
    while (g_set_names_count < PARK_EDITOR_SETS && (got = sceKernelGetdents(fd, buf, sizeof(buf))) > 0)
        for (int off = 0; off + 8 <= got && g_set_names_count < PARK_EDITOR_SETS;) {
            uint16_t reclen = *(uint16_t *)(void *)(buf + off + 4);
            uint8_t namlen = (uint8_t)buf[off + 7];
            if (!reclen)
                break;
            const char *file = buf + off + 8;
            if (buf[off + 6] == 8 /* DT_REG */ && namlen > 4 && namlen - 4 < PARK_EDITOR_SET_NAME &&
                !strcmp(file + namlen - 4, ".set")) {
                char *to = g_set_names[g_set_names_count];
                memcpy(to, file, namlen - 4u), to[namlen - 4] = 0;
                if (name_ok(to))
                    g_set_names_count++;
            }
            off += reclen;
        }
    sceKernelClose(fd);
    qsort(g_set_names, (size_t)g_set_names_count, sizeof(g_set_names[0]), by_name);
}

// Writes the set in memory to <name>.set through a .tmp and a rename. 1 on success.
static int set_write(const char *name) {
    char path[160], tmp[168], line[256], out[4096];
    size_t used = 0;
    sceKernelMkdir(RS_SETS_DIR, 0777);
    set_path(path, sizeof(path), name, ".set");
    set_path(tmp, sizeof(tmp), name, ".tmp");
    int fd = sceKernelOpen(tmp, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0666);
    if (fd < 0)
        return 0;
    int ok = 1;
    for (int i = -1; i < g_set_count && ok; i++) {
        int n;
        if (i < 0)
            n = snprintf(line, sizeof(line), RS_SET_MAGIC "\n");
        else {
            const SaveDbPlacedObject *o = &g_set[i];
            n = snprintf(line, sizeof(line), "%s %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n", o->item, (double)o->position[0],
                         (double)o->position[1], (double)o->position[2], (double)o->rotation[0], (double)o->rotation[1],
                         (double)o->rotation[2], (double)o->rotation[3]);
        }
        if (used + (size_t)n > sizeof(out))
            ok = (size_t)sceKernelWrite(fd, out, used) == used, used = 0;
        memcpy(out + used, line, (size_t)n), used += (size_t)n;
    }
    if (ok && used)
        ok = (size_t)sceKernelWrite(fd, out, used) == used;
    if (ok)
        sceKernelFsync(fd);
    sceKernelClose(fd);
    if (ok)
        ok = sceKernelRename(tmp, path) == 0;
    if (!ok)
        sceKernelUnlink(tmp);
    return ok;
}

// Reads <name>.set into the set in memory (untouched on failure). Returns the object count, -1 if unreadable or damaged.
static int set_read(const char *name) {
    static SaveDbPlacedObject loaded[SAVE_DB_MAX_PLACED_PER_MAP];
    char path[160], line[256];
    set_path(path, sizeof(path), name, ".set");
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    int n = 0, ok = fgets(line, sizeof(line), f) && !strncmp(line, RS_SET_MAGIC, sizeof(RS_SET_MAGIC) - 1);
    while (ok && n < SAVE_DB_MAX_PLACED_PER_MAP && fgets(line, sizeof(line), f)) {
        SaveDbPlacedObject *o = &loaded[n];
        char *sp = strchr(line, ' '), *end;
        if (!sp || sp == line || sp - line >= (long)sizeof(o->item)) {
            ok = line[0] == '\n' || line[0] == 0; // a blank line is fine, anything else is damage
            continue;
        }
        memset(o, 0, sizeof(*o));
        memcpy(o->item, line, (size_t)(sp - line));
        float v[7];
        const char *at = sp;
        for (int k = 0; k < 7 && ok; k++) {
            v[k] = strtof(at, &end);
            ok = end != at && isfinite(v[k]);
            at = end;
        }
        if (!ok)
            break;
        float q = v[3] * v[3] + v[4] * v[4] + v[5] * v[5] + v[6] * v[6];
        ok = q > 0.5f && q < 1.5f && fabsf(v[0]) < 1e4f && fabsf(v[1]) < 1e4f && fabsf(v[2]) < 1e4f;
        memcpy(o->position, v, sizeof(o->position));
        memcpy(o->rotation, v + 3, sizeof(o->rotation));
        n++;
    }
    fclose(f);
    if (!ok || !n)
        return -1;
    memcpy(g_set, loaded, (size_t)n * sizeof(loaded[0]));
    g_set_count = n, g_set_next = n;
    return n;
}

// A set is the selected object and every object within `radius` of it, stored relative to the selected one (the anchor).
static void set_save(const SaveDbPlacedObject *layout, int sel, int n, float radius, const char *name) {
    g_set_count = g_set_next = 0;
    g_set_name[0] = 0;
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
    char t[128];
    if (!name[0])
        snprintf(t, sizeof(t), "Set kept in memory: %d object(s).", g_set_count);
    else if (!name_ok(name))
        snprintf(t, sizeof(t), "Set kept in memory (%d), not saved: bad name.", g_set_count);
    else {
        int known = 0;
        for (int i = 0; i < g_set_names_count; i++)
            known |= !strcmp(g_set_names[i], name);
        if (!known && g_set_names_count == PARK_EDITOR_SETS)
            snprintf(t, sizeof(t), "Set kept in memory (%d), not saved: %d sets already, delete one.", g_set_count, PARK_EDITOR_SETS);
        else if (!set_write(name))
            snprintf(t, sizeof(t), "Set kept in memory (%d), not saved: cannot write the file.", g_set_count);
        else {
            snprintf(g_set_name, sizeof(g_set_name), "%s", name);
            snprintf(t, sizeof(t), "Set \"%s\" saved: %d object(s).", name, g_set_count);
            g_set_names_stale = 1;
        }
    }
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

void park_editor_tick(uint64_t client) {
    static SaveDbPlacedObject layout[SAVE_DB_MAX_PLACED_PER_MAP];
    static uint64_t entities[SAVE_DB_MAX_PLACED_PER_MAP];
    static ParkEditorRow rows[SAVE_DB_MAX_PLACED_PER_MAP];
    if (!cfg_enabled("park_editor"))
        return;
    int request, op;
    uint64_t id;
    float v[3];
    char name[PARK_EDITOR_SET_NAME];
    lock();
    request = g_request.pending, op = g_request.op, id = g_request.id;
    memcpy(v, g_request.value, sizeof(v));
    memcpy(name, g_request.name, sizeof(name));
    g_request.pending = 0;
    unlock();
    set_place_step();
    if (!request && sceKernelGetProcessTime() - g_view_wanted > RS_VIEW_US)
        return;
    if (g_set_names_stale)
        sets_scan();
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
                set_save(layout, sel, n, v[0], name);
            break;
        case PARK_EDIT_SET_LOAD: {
            int got = name_ok(name) ? set_read(name) : -1;
            char t[128];
            if (got < 0)
                snprintf(t, sizeof(t), "Cannot read set \"%s\".", name);
            else {
                snprintf(g_set_name, sizeof(g_set_name), "%s", name);
                snprintf(t, sizeof(t), "Set \"%s\" loaded: %d object(s).", name, got);
            }
            status(t);
            break;
        }
        case PARK_EDIT_SET_DELETE: {
            char path[160];
            set_path(path, sizeof(path), name, ".set");
            status(name_ok(name) && sceKernelUnlink(path) == 0 ? "Set deleted." : "Cannot delete that set.");
            if (!strcmp(g_set_name, name))
                g_set_name[0] = 0;
            g_set_names_stale = 1;
            break;
        }
        case PARK_EDIT_PICK: {
            float m[16];
            int best = -1;
            float best_tan = 1e9f;
            if (!rs_view_pose(client, m)) {
                status("No view pose to aim with.");
                break;
            }
            for (int i = 0; i < n; i++) { // the camera looks down -row2 (rows right, up, back, position)
                float d[3] = {layout[i].position[0] - m[12], layout[i].position[1] - m[13], layout[i].position[2] - m[14]};
                float t = -(d[0] * m[8] + d[1] * m[9] + d[2] * m[10]);
                float perp2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2] - t * t;
                if (t < 0.5f || t > RS_PICK_RANGE || perp2 < 0)
                    continue;
                float perp = sqrtf(perp2), reach = RS_PICK_TAN * t > RS_PICK_MIN ? RS_PICK_TAN * t : RS_PICK_MIN;
                if (perp <= reach && perp / t < best_tan)
                    best = i, best_tan = perp / t;
            }
            if (best < 0)
                status("Nothing under the view's centre. Aim at an object's origin.");
            else {
                g_selected = layout[best].id;
                status("Picked the object under the view.");
            }
            break;
        }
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
    g_view.set_names = g_set_names_count;
    memcpy(g_view.sets, g_set_names, sizeof(g_view.sets));
    memcpy(g_view.set_name, g_set_name, sizeof(g_view.set_name));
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
