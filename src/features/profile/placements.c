// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/multiplayer/session_objects.h"

// local_placements=1: the saving half of ReSkate's Extension/Objects/local_placements_runtime.cpp
// (placement_message_hook, placement_apply_hook, placement_finish_batch). The placement manager's message handler
// (vtable [0]) and the recipe apply callback are hooked: during one message, every applied recipe is recorded with
// its entity, then the manager's id -> entity table is read. Those hooks only copy; the client tick turns them into
// the map's saved layout (objects.sqlite3, save_db_placements.c). Only explicit delete messages remove saved objects,
// as ReSkate. Restore (ReSkate update_placement_restore / update_placement_creates): once the level has run a few
// seconds, the client tick prepares each saved object, one at a time, as the recipe the native create message builds
// (PlacementCreateRecipe); the placement manager's tick hook then sends it to the server create on the server thread
// (ReSkate's park tick; not the client tick's thread on 1.29, console log 2026-10-21; CLAUDE.md allows a game call from a
// hook, on the calling thread, when the game waits for the result), once the level-ready message 0x09b7ea47 came for
// that manager (it comes once per load: sending after it, from the message hook, restored one object only). The local
// player is found as the native create branch does, from the connection of the placement messages. In an online session
// every edit goes to session_objects.c instead (nothing saved, nothing restored), which creates and deletes through the
// same tick (placements_create / placements_delete). notes/re/objects_placements.md
// log_placements=1 logs each message's type and the table count before and after.

#if defined(ADDR_PLACEMENT_MANAGER_VTABLE)
#define RS_MAX_LOGGED 200
#define RS_MAX_APPLIED 64
#define RS_MAX_LIVE 1024

typedef void (*message_fn)(uint64_t manager, const void *message);
// PS4 apply: the recipe in rdi, the 24-byte entity reference by value on the stack (PC: entity pointer, recipe).
typedef struct {
    uint64_t words[3];
} EntityRef;
typedef uint64_t (*apply_fn)(const uint32_t *recipe, EntityRef entity);
// (manager, recipe array: count at -4 then 0x50-byte recipes, message byte +0x54, server player, copy flag)
typedef void (*server_create_fn)(uint64_t manager, const uint32_t *recipes, uint32_t flag, uint64_t player, uint32_t copy);
// (manager, &{u32 *begin, u32 *end}, reason (log only), notify players, unused): the delete-list message branch's call
typedef void (*server_delete_fn)(uint64_t manager, const uint32_t *const *ids, uint32_t reason, uint32_t notify, uint64_t unused);
typedef uint64_t (*tick_fn)(uint64_t manager, float delta);
#define RS_RESTORE_DELAY_US 5000000u    // ReSkate waits 3 s after the map; the level settles first
#define RS_RESTORE_TIMEOUT_US 30000000u // as ReSkate: an unacknowledged restore is skipped

typedef struct {
    uint64_t entity;
    uint32_t words[20]; // ReSkate PlacementApplied::words: item hash [0], variant [1], position [8..10],
                        // rotation [12..15], mode [16] (1 confirmed, 4 preview)
} Applied;

static Detour g_message_detour, g_apply_detour, g_tick_detour;
static server_create_fn g_server_create;
static server_delete_fn g_server_delete;
static volatile int g_message_installed, g_apply_installed, g_tick_installed;
static volatile uint64_t g_ready_manager; // the manager whose level-ready message (0x09b7ea47) came, 0 after an unload
// placements_create: the thread inside its server create and the entity the create applied.
static volatile uint64_t g_create_thread, g_created_entity;

// Filled by the hooks (any thread), drained by the client tick, under g_lock.
static volatile int g_lock;
static struct {
    uint64_t manager;
    int applied_count, dropped;
    Applied applied[RS_MAX_APPLIED];
    int deleted; // an explicit delete message ran; live[] is the table after it
    int live_count;
    uint64_t live_us; // when live[] was read
    uint64_t live[RS_MAX_LIVE];
} g_queue;
static volatile uint64_t g_batch_thread; // the thread inside the message handler, 0 outside
static volatile uint64_t g_message_thread, g_connection; // last placement message's thread and its connection (+0x18)

// The current map's layout, client tick only. entity is 0 for a saved object not spawned this session.
static struct {
    SaveDbPlacedObject object;
    uint64_t entity;
    uint8_t restore_tried;
} g_layout[SAVE_DB_MAX_PLACED_PER_MAP];
static int g_inflight = -1; // layout index whose restore create was sent, not yet seen applied
static uint64_t g_inflight_since, g_manager_since;
static int g_layout_count, g_layout_loaded;
static char g_map[16];
static uint64_t g_layout_manager, g_next_id = 1;

static void lock(void) {
    while (__sync_lock_test_and_set(&g_lock, 1))
        ;
}
static void unlock(void) { __sync_lock_release(&g_lock); }

// The table count at +0x1c, or -1 when the manager is not the game's placement manager.
static int64_t table_count(uint64_t manager) {
    if (!readable(manager, 0x20, NULL, NULL) || *(const volatile uint64_t *)manager != g_base + ADDR_PLACEMENT_MANAGER_VTABLE)
        return -1;
    uint32_t size = *(const volatile uint32_t *)(manager + 0x18), count = *(const volatile uint32_t *)(manager + 0x1c);
    return size && size <= 65536 && count <= 65536 ? (int64_t)count : -1;
}

// ReSkate placement_manager_ids: the entities of the id -> entity table (node {u32 id, entity +8, next +0x18}).
// Returns the count, -1 if unreadable or changed during the read (never an empty world by mistake). ids may be NULL.
static int read_table(uint64_t manager, uint64_t *out, uint32_t *ids, int max) {
    int64_t count = table_count(manager);
    if (count < 0 || count > max)
        return -1;
    uint64_t buckets = *(const volatile uint64_t *)(manager + 0x10);
    uint32_t size = *(const volatile uint32_t *)(manager + 0x18);
    int n = 0;
    if (!readable(buckets, size * 8ull, NULL, NULL))
        return -1;
    for (uint32_t b = 0; b < size; b++)
        for (uint64_t node = *(const volatile uint64_t *)(buckets + b * 8ull); node;
             node = *(const volatile uint64_t *)(node + 0x18)) {
            if (n == count || !readable(node, 0x20, NULL, NULL))
                return -1; // a cycle or a list mutated mid-read
            if (ids)
                ids[n] = *(const volatile uint32_t *)node;
            out[n++] = *(const volatile uint64_t *)(node + 8);
        }
    return n == count ? n : -1;
}
static int read_live(uint64_t manager, uint64_t *out, int max) { return read_table(manager, out, NULL, max); }

// Explicit object deletes (ReSkate placement_finish_batch).
static int deletes_objects(uint32_t type) {
    return type == 0x9a1d7771 || type == 0xe6f66136 || type == 0x8898bdc0 || type == 0xd124eaf0;
}

// The native create branch's player (PC 0x142eb5790, inlined on PS4): the first entry of the connection's +0x6c8
// vector whose +0xd68 is 0, then its +0xd08. 0 if anything is unreadable.
static uint64_t local_player(uint64_t connection) {
    if (!connection || !readable(connection + 0x6c8, 16, NULL, NULL))
        return 0;
    uint64_t begin = *(const volatile uint64_t *)(connection + 0x6c8), end = *(const volatile uint64_t *)(connection + 0x6d0);
    if (!begin || end < begin || (end - begin) % 8 || end - begin > 64 * 8 || !readable(begin, end - begin, NULL, NULL))
        return 0;
    for (uint64_t at = begin; at < end; at += 8) {
        uint64_t entry = *(const volatile uint64_t *)at;
        if (entry && readable(entry + 0xd08, 0x68, NULL, NULL) && *(const volatile uint32_t *)(entry + 0xd68) == 0)
            return *(const volatile uint64_t *)(entry + 0xd08);
    }
    return 0;
}

// The native simulation owner of `player` (ReSkate update_placement_creates): component +0x98, the component being
// player - parent offset + component offset (registered offsets read by the create branch). 0 if unreadable.
static int native_owner(uint64_t player, uint64_t *owner) {
    int64_t delta = (int64_t)*(const volatile uint32_t *)(g_base + ADDR_PLAYER_COMPONENT_OFFSET) -
                    (int64_t)*(const volatile uint32_t *)(g_base + ADDR_PLAYER_PARENT_OFFSET);
    uint64_t component = player + (uint64_t)delta;
    if (player < 0x20000 || delta < -0x10000 || delta > 0x10000 || !readable(component + 0x98, 8, NULL, NULL))
        return 0;
    *owner = *(const volatile uint64_t *)(component + 0x98);
    return 1;
}

// PlacementCreateRecipe: header {0, 0, 1, 1} (count 1 at words - 4), then the 20 recipe words.
typedef struct {
    uint32_t header[4];
    uint32_t words[20];
} __attribute__((aligned(16))) Recipe;
static void fill_recipe(Recipe *r, uint32_t hash, const float *position, const float *rotation, uint64_t owner) {
    memset(r, 0, sizeof(*r));
    r->header[2] = r->header[3] = 1;
    r->words[0] = hash;
    r->words[2] = 0x7f; // the free-roam drop's park context
    memcpy(r->words + 4, &owner, sizeof(owner));
    memcpy(r->words + 8, position, 3 * sizeof(float));
    r->words[11] = 0x3f800000; // w = 1
    memcpy(r->words + 12, rotation, 4 * sizeof(float));
    r->words[16] = 1; // confirmed object
    r->words[17] = 3; // retail scripted-create source
}

// A restore create prepared by the client tick, sent from the placement tick hook on the server thread (the client tick
// is another thread on 1.29). The game waits for the create there.
static Recipe g_send_recipe;
// A menu delete's entity, removed by the placement tick hook (server thread), as the session objects' deletes.
static volatile uint64_t g_delete_entity, g_delete_manager;
static volatile int g_send_ready;
static volatile uint64_t g_send_manager, g_send_player;
static volatile int g_send_index;

// A park editor edit (features/profile/park_editor.c, placements_edit): prepared by the client tick, run by the placement
// tick hook (server delete of `entity`, then a server create of `pose` when `create`), finished by the client tick.
static struct {
    volatile int state; // 0 idle, 1 queued for the tick, 2 ran (deleted / created are set)
    uint64_t manager, entity, created;
    int create, deleted;
    PlacementPose pose;
} g_edit;
static uint64_t g_edit_id;
static SaveDbPlacedObject g_edit_object;
static int g_edit_keeps; // the edit leaves g_edit_object in the layout (0: a delete)

static uint64_t apply_hook(const uint32_t *recipe, EntityRef entity) {
    uint64_t r = ((apply_fn)g_apply_detour.StubPtr)(recipe, entity);
    if (g_create_thread && g_create_thread == (uint64_t)scePthreadSelf()) { // placements_create's own: not an edit
        if (!g_created_entity)
            g_created_entity = entity.words[0];
        return r;
    }
    if (g_batch_thread && g_batch_thread == (uint64_t)scePthreadSelf() && readable((uint64_t)recipe, 80, NULL, NULL)) {
        lock();
        if (g_queue.applied_count < RS_MAX_APPLIED) {
            Applied *a = &g_queue.applied[g_queue.applied_count++];
            a->entity = entity.words[0];
            memcpy(a->words, recipe, sizeof(a->words));
        } else {
            g_queue.dropped++;
        }
        unlock();
    }
    return r;
}

static void message_hook(uint64_t manager, const void *message) {
    static volatile int logged;
    static uint64_t live[RS_MAX_LIVE];
    static volatile int live_lock;
    int n = cfg_enabled("log_placements") ? __sync_fetch_and_add(&logged, 1) : RS_MAX_LOGGED;
    uint32_t type = *(const volatile uint32_t *)((uint64_t)message + 0xc);
    int64_t before = n < RS_MAX_LOGGED ? table_count(manager) : 0;
    int capture = g_apply_installed && table_count(manager) >= 0;
    if (capture) {
        uint64_t connection = *(const volatile uint64_t *)((uint64_t)message + 0x18);
        g_message_thread = (uint64_t)scePthreadSelf();
        if (connection && local_player(connection))
            g_connection = connection;
    }
    uint64_t previous = g_batch_thread;
    if (capture)
        g_batch_thread = (uint64_t)scePthreadSelf();
    ((message_fn)g_message_detour.StubPtr)(manager, message);
    g_batch_thread = previous;
    // 0x09b7ea47: the level's placements arrived, it is ready (objects 0 -> 1 with the restore of 2026-10-23); creates sent
    // earlier in the load (back from the stadium, after 0x52d00be9) were never acknowledged. 0x4963ab67 opens a load and
    // 0x840d85e2 an unload in every log: the manager can be reused by the next level.
    if (capture && type == 0x09b7ea47u)
        g_ready_manager = manager;
    else if (capture && (type == 0x4963ab67u || type == 0x840d85e2u) && g_ready_manager == manager)
        g_ready_manager = 0;
    if (capture && deletes_objects(type)) {
        while (__sync_lock_test_and_set(&live_lock, 1))
            ;
        int count = read_live(manager, live, RS_MAX_LIVE);
        lock();
        if (count >= 0 && (!g_queue.manager || g_queue.manager == manager)) {
            g_queue.deleted = 1;
            g_queue.live_count = count;
            g_queue.live_us = sceKernelGetProcessTime();
            memcpy(g_queue.live, live, count * sizeof(live[0]));
        }
        unlock();
        __sync_lock_release(&live_lock);
    }
    if (capture) {
        static volatile int checked;
        uint64_t entity = 0;
        lock();
        g_queue.manager = manager;
        if (type == 0x705a6a69 && g_queue.applied_count)
            entity = g_queue.applied[g_queue.applied_count - 1].entity;
        unlock();
        if (entity && __sync_fetch_and_add(&checked, 1) < 5) { // console check: apply's entity is the table's
            while (__sync_lock_test_and_set(&live_lock, 1))
                ;
            int count = read_live(manager, live, RS_MAX_LIVE), found = 0;
            for (int i = 0; i < count && !found; i++)
                found = live[i] == entity;
            __sync_lock_release(&live_lock);
            rs_log("OrbiSkate: [+%lu ms] placements: created entity 0x%llx %s in the table (%d entries)", elapsed_ms(),
                   (unsigned long long)entity, found ? "found" : "NOT found", count);
        }
    }
    if (n < RS_MAX_LOGGED)
        rs_log("OrbiSkate: [+%lu ms] placements: message 0x%08x, manager 0x%lx, objects %ld -> %ld", elapsed_ms(), type,
               (unsigned long)manager, (long)before, (long)table_count(manager));
}

// Server thread, every server update (ReSkate park_tick_hook): the restore create prepared by the client tick, then the
// session objects' creates and deletes. The game waits for these calls here.
static uint64_t tick_hook(uint64_t manager, float delta) {
    uint64_t r = ((tick_fn)g_tick_detour.StubPtr)(manager, delta);
    static volatile int logged;
    if (!logged) {
        logged = 1;
        rs_log("OrbiSkate: [+%lu ms] placements: tick hook on thread 0x%llx (message thread 0x%llx), manager 0x%llx", elapsed_ms(),
               (unsigned long long)(uint64_t)scePthreadSelf(), (unsigned long long)g_message_thread, (unsigned long long)manager);
    }
    int ready = manager && manager == g_ready_manager;
    if (ready && g_send_ready && g_server_create && manager == g_send_manager) {
        g_send_ready = 0;
        __sync_synchronize();
        uint64_t previous = g_batch_thread;
        g_batch_thread = (uint64_t)scePthreadSelf(); // the apply hook records the create
        g_server_create(manager, g_send_recipe.words, 0, g_send_player, 0);
        g_batch_thread = previous;
        rs_log("OrbiSkate: [+%lu ms] placements: restore create %d sent from the placement tick (player 0x%llx)", elapsed_ms(),
               g_send_index, (unsigned long long)g_send_player);
    }
    if (ready && g_delete_entity && manager == g_delete_manager) { // a saved object deleted from the menu
        uint64_t entity = g_delete_entity;
        int n = placements_delete(manager, &entity, 1);
        if (n >= 0) {
            g_delete_entity = 0;
            rs_log("OrbiSkate: [+%lu ms] placements: entity 0x%llx deleted from the menu (%d removed)", elapsed_ms(),
                   (unsigned long long)entity, n);
        }
    }
    if (ready && g_edit.state == 1 && manager == g_edit.manager) {
        g_edit.deleted = g_edit.entity ? placements_delete(manager, &g_edit.entity, 1) : 0;
        g_edit.created = g_edit.create && g_edit.deleted >= 0 ? placements_create(manager, &g_edit.pose) : 0;
        __sync_synchronize();
        g_edit.state = 2;
    }
    if (manager)
        session_objects_server_tick(manager, ready);
    return r;
}

uint64_t placements_create(uint64_t manager, const PlacementPose *pose) {
    static Recipe recipe; // the placement tick only, one call at a time
    uint64_t player = local_player(g_connection), owner = 0;
    if (!g_server_create || table_count(manager) < 0 || !player || !native_owner(player, &owner))
        return 0;
    fill_recipe(&recipe, pose->hash, pose->position, pose->rotation, owner);
    g_created_entity = 0;
    g_create_thread = (uint64_t)scePthreadSelf();
    g_server_create(manager, recipe.words, 0, player, 0);
    g_create_thread = 0;
    return g_created_entity;
}

int placements_delete(uint64_t manager, const uint64_t *entities, int count) {
    static uint64_t live[RS_MAX_LIVE];
    static uint32_t ids[RS_MAX_LIVE], doomed[64];
    int total = g_server_delete ? read_table(manager, live, ids, RS_MAX_LIVE) : -1, n = 0;
    if (total < 0)
        return -1;
    for (int i = 0; i < total && n < 64; i++)
        for (int j = 0; j < count; j++)
            if (entities[j] && live[i] == entities[j]) {
                doomed[n++] = ids[i];
                break;
            }
    if (n) {
        const uint32_t *vector[3] = {doomed, doomed + n, doomed + n};
        g_server_delete(manager, vector, 1, 0, 0);
    }
    return n;
}

int placements_live_sync(void) {
    return g_message_installed && g_apply_installed && g_tick_installed && g_server_create && g_server_delete;
}

// ReSkate world_map_key from the level's asset name (world_layer_scan.cpp maps), "" for other levels.
static const char *map_key(const char *path) {
    static const struct {
        const char *level, *key;
    } maps[] = {{"bam_levelroot", "bam"},      {"dingolevel_isle_of_grom", "grom"},     {"dingolevel_ftue_island", "ftue"},
                {"dingolevel_sdm_int_001", "stadium_1"}, {"dingolevel_sdm_int_002", "stadium_2"}, {"dingolevel_mpr", "mpr"}};
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    for (size_t i = 0; i < sizeof(maps) / sizeof(maps[0]); i++)
        if (ieq(name, maps[i].level))
            return maps[i].key;
    return "";
}

// ReSkate valid_placed_object, scale excepted.
static int valid_object(const SaveDbPlacedObject *o) {
    if (strncmp(o->item, "own_bk", 6) != 0)
        return 0;
    for (int i = 0; i < 3; i++)
        if (!(o->position[i] > -100000.0f && o->position[i] < 100000.0f)) // false for NaN
            return 0;
    float norm = 0;
    for (int i = 0; i < 4; i++)
        norm += o->rotation[i] * o->rotation[i];
    return norm > 0.98f && norm < 1.02f;
}

// ReSkate placement_from_applied: confirmed objects (mode 1) of variant 0 with a build-kit item.
static int from_applied(const Applied *a, SaveDbPlacedObject *o) {
    const char *key = a->words[16] == 1 && a->words[1] == 0 ? cosmetics_build_kit_key(a->words[0]) : NULL;
    if (!key || strlen(key) >= sizeof(o->item))
        return 0;
    memset(o, 0, sizeof(*o));
    for (size_t i = 0; key[i]; i++)
        o->item[i] = (char)(key[i] >= 'A' && key[i] <= 'Z' ? key[i] | 0x20 : key[i]);
    memcpy(o->position, a->words + 8, sizeof(o->position));
    memcpy(o->rotation, a->words + 12, sizeof(o->rotation));
    return valid_object(o);
}

static int same_pose(const SaveDbPlacedObject *a, const SaveDbPlacedObject *b) {
    float distance = 0, dot = 0;
    for (int i = 0; i < 3; i++)
        distance += (a->position[i] - b->position[i]) * (a->position[i] - b->position[i]);
    for (int i = 0; i < 4; i++)
        dot += a->rotation[i] * b->rotation[i];
    return strcmp(a->item, b->item) == 0 && distance < 0.0001f && (dot > 0.99999f || dot < -0.99999f);
}

static void save_layout(void) {
    static SaveDbPlacedObject objects[SAVE_DB_MAX_PLACED_PER_MAP];
    for (int i = 0; i < g_layout_count; i++)
        objects[i] = g_layout[i].object;
    int kept = save_db_set_placed_objects(g_map, objects, g_layout_count);
    rs_log("OrbiSkate: [+%lu ms] placements: '%s' layout %s (%d object(s))", elapsed_ms(), g_map,
           kept ? "queued for saving" : "NOT kept", g_layout_count);
}

// Client tick: the hooks' queue into the map's layout (ReSkate placement_finish_batch).
static void drain_queue(const char *level, const char *lm) {
    static int queue_logged;
    static Applied applied[RS_MAX_APPLIED];
    static uint64_t live[RS_MAX_LIVE];
    uint64_t manager, live_us;
    int applied_count, live_count, deleted, dropped;
    lock();
    manager = g_queue.manager;
    applied_count = g_queue.applied_count;
    memcpy(applied, g_queue.applied, applied_count * sizeof(applied[0]));
    deleted = g_queue.deleted;
    live_count = g_queue.live_count;
    live_us = g_queue.live_us;
    if (deleted)
        memcpy(live, g_queue.live, live_count * sizeof(live[0]));
    dropped = g_queue.dropped;
    g_queue.applied_count = g_queue.deleted = g_queue.dropped = 0;
    unlock();
    if (!*g_map || !g_layout_loaded) {
        if (applied_count && queue_logged++ < 20)
            rs_log("OrbiSkate: [+%lu ms] placements: %d applied recipe(s) outside a known map (level '%s', lm '%s'), "
                   "not saved", elapsed_ms(), applied_count, level, lm);
        return;
    }
    if (manager && manager != g_layout_manager) { // a new level: last session's entities are gone, restore again
        for (int i = 0; i < g_layout_count; i++)
            g_layout[i].entity = g_layout[i].restore_tried = 0;
        g_layout_manager = manager;
        g_manager_since = sceKernelGetProcessTime();
        g_inflight = -1;
        g_delete_entity = 0; // gone with the level
    }
    if (dropped)
        rs_log("OrbiSkate: placements: %d applied recipe(s) dropped (queue full)", dropped);
    if (session_objects_owns_world()) { // session edits: shared, never saved
        for (int k = 0; k < applied_count; k++) {
            SaveDbPlacedObject o;
            if (!from_applied(&applied[k], &o))
                continue;
            PlacementPose pose = {applied[k].words[0], {0}, {0}};
            memcpy(pose.position, o.position, sizeof(pose.position));
            memcpy(pose.rotation, o.rotation, sizeof(pose.rotation));
            session_objects_local_applied(applied[k].entity, &pose);
        }
        if (deleted)
            session_objects_local_live(live, live_count, live_us);
        return;
    }
    int changed = 0;
    for (int k = 0; k < applied_count; k++) {
        SaveDbPlacedObject o;
        if (!from_applied(&applied[k], &o)) {
            if (queue_logged++ < 20)
                rs_log("OrbiSkate: placements: recipe not saved: item 0x%08x variant %u mode %u", applied[k].words[0],
                       applied[k].words[1], applied[k].words[16]);
            continue;
        }
        int i = 0;
        while (i < g_layout_count && g_layout[i].entity != applied[k].entity)
            i++;
        if (i < g_layout_count) { // a tracked object moved or changed
            if (!same_pose(&g_layout[i].object, &o)) {
                o.id = g_layout[i].object.id;
                g_layout[i].object = o;
                changed = 1;
            }
            continue;
        }
        for (i = 0; i < g_layout_count && (g_layout[i].entity || !same_pose(&g_layout[i].object, &o)); i++)
            ;
        if (i < g_layout_count) { // ReSkate claim_restore: a saved object came back
            g_layout[i].entity = applied[k].entity;
            g_layout[i].restore_tried = 1;
            if (i == g_inflight)
                g_inflight = -1;
            rs_log("OrbiSkate: [+%lu ms] placements: '%s' object %llu %s restored, entity 0x%llx", elapsed_ms(), g_map,
                   (unsigned long long)g_layout[i].object.id, g_layout[i].object.item, (unsigned long long)applied[k].entity);
        } else if (g_layout_count < SAVE_DB_MAX_PLACED_PER_MAP) {
            o.id = g_next_id++;
            g_layout[g_layout_count].object = o;
            g_layout[g_layout_count].restore_tried = 1;
            g_layout[g_layout_count++].entity = applied[k].entity;
            changed = 1;
            rs_log("OrbiSkate: [+%lu ms] placements: '%s' object %llu %s at %.2f %.2f %.2f, entity 0x%llx", elapsed_ms(),
                   g_map, (unsigned long long)o.id, o.item, o.position[0], o.position[1], o.position[2],
                   (unsigned long long)applied[k].entity);
        }
    }
    if (deleted) { // tracked objects missing from the table after an explicit delete
        int n = 0;
        for (int i = 0; i < g_layout_count; i++) {
            int alive = !g_layout[i].entity;
            for (int j = 0; !alive && j < live_count; j++)
                alive = live[j] == g_layout[i].entity;
            if (alive)
                g_layout[n++] = g_layout[i];
            else
                rs_log("OrbiSkate: [+%lu ms] placements: '%s' object %llu %s deleted", elapsed_ms(), g_map,
                       (unsigned long long)g_layout[i].object.id, g_layout[i].object.item);
        }
        if (n != g_layout_count) {
            changed = 1;
            g_inflight = -1; // indexes moved
        }
        g_layout_count = n;
    }
    if (changed)
        save_layout();
}

// Client tick: sends the next saved object not yet in the level to the server create (ReSkate
// update_placement_restore + update_placement_creates, PlacementCreateRecipe). One at a time.
static void restore_next(void) {
    static int refused_logged;
    uint64_t now = sceKernelGetProcessTime(), owner = 0;
    if (session_objects_owns_world())
        return;
    if (!g_layout_loaded || !g_layout_manager || now - g_manager_since < RS_RESTORE_DELAY_US)
        return;
    if (g_inflight >= 0) {
        if (now - g_inflight_since < RS_RESTORE_TIMEOUT_US)
            return;
        rs_log("OrbiSkate: [+%lu ms] placements: object %llu did not acknowledge its restore, skipped", elapsed_ms(),
               (unsigned long long)g_layout[g_inflight].object.id);
        g_inflight = -1;
        g_send_ready = 0;
    }
    if (g_send_ready)
        return; // prepared, waiting for the next placement message
    int i = 0;
    while (i < g_layout_count && (g_layout[i].entity || g_layout[i].restore_tried))
        i++;
    if (i == g_layout_count)
        return;
    uint64_t player = local_player(g_connection);
    const char *why = !g_message_thread ? "no placement message seen yet"
                      : !g_tick_installed                                ? "no placement tick hook"
                      : table_count(g_layout_manager) < 0                ? "no placement manager"
                      : !player                                          ? "no local player"
                      : !native_owner(player, &owner)                    ? "no native owner"
                      : !g_server_create                                 ? "server create bytes mismatch"
                                                                         : NULL;
    if (why) {
        if (refused_logged++ < 5)
            rs_log("OrbiSkate: [+%lu ms] placements: restore of '%s' waits: %s", elapsed_ms(), g_map, why);
        return;
    }
    g_layout[i].restore_tried = 1;
    const SaveDbPlacedObject *o = &g_layout[i].object;
    uint32_t hash = cosmetics_build_kit_hash(o->item);
    if (!hash) {
        rs_log("OrbiSkate: placements: object %llu %s: item not installed, kept in the save", (unsigned long long)o->id,
               o->item);
        return;
    }
    fill_recipe(&g_send_recipe, hash, o->position, o->rotation, owner);
    g_inflight = i;
    g_inflight_since = now;
    g_send_manager = g_layout_manager;
    g_send_player = player;
    g_send_index = i;
    __sync_synchronize();
    g_send_ready = 1;
    rs_log("OrbiSkate: [+%lu ms] placements: restore of '%s' object %llu %s queued for the placement tick (player 0x%llx owner 0x%llx)",
           elapsed_ms(), g_map, (unsigned long long)o->id, o->item, (unsigned long long)player, (unsigned long long)owner);
}

// BUILD > SAVED OBJECTS: one menu request at a time, handled by the client tick; the rows copied for the menu.
static volatile int g_request_op, g_view_lock, g_view_count;
static volatile uint64_t g_request_id, g_view_wanted_us;
static PlacementRow g_view[PLACEMENTS_MAX_ROWS];

int placements_request(uint64_t id, int op) {
    if (g_request_op)
        return 0;
    g_request_id = id;
    __sync_synchronize();
    g_request_op = op;
    return 1;
}

int placements_rows(PlacementRow *out, int max) {
    g_view_wanted_us = sceKernelGetProcessTime();
    while (__sync_lock_test_and_set(&g_view_lock, 1))
        ;
    int n = g_view_count < max ? g_view_count : max;
    memcpy(out, g_view, n * sizeof(out[0]));
    __sync_lock_release(&g_view_lock);
    return n;
}

static void handle_request(void) {
    int op = g_request_op;
    __sync_synchronize();
    uint64_t id = g_request_id;
    if (!op)
        return;
    int i = 0;
    while (i < g_layout_count && g_layout[i].object.id != id)
        i++;
    if (i == g_layout_count || session_objects_owns_world()) {
        g_request_op = 0; // unknown object or a session's world: nothing to do
        return;
    }
    if (i == g_inflight || (op == PLACEMENTS_DELETE && g_layout[i].entity && g_delete_entity))
        return; // its create or an earlier delete is still on the way: wait
    if (op == PLACEMENTS_PLACE_AGAIN) {
        if (!g_layout[i].entity)
            g_layout[i].restore_tried = 0; // restore_next sends it again
    } else {
        if (g_layout[i].entity) {
            g_delete_manager = g_layout_manager;
            __sync_synchronize();
            g_delete_entity = g_layout[i].entity;
        }
        rs_log("OrbiSkate: [+%lu ms] placements: '%s' object %llu %s deleted from the menu", elapsed_ms(), g_map,
               (unsigned long long)id, g_layout[i].object.item);
        memmove(&g_layout[i], &g_layout[i + 1], (g_layout_count - i - 1) * sizeof(g_layout[0]));
        g_layout_count--;
        if (g_inflight > i)
            g_inflight--;
        save_layout();
    }
    g_request_op = 0;
}

static void publish_view(void) {
    if (sceKernelGetProcessTime() - g_view_wanted_us > 1000000u)
        return; // the menu is not looking
    while (__sync_lock_test_and_set(&g_view_lock, 1))
        ;
    // ponytail: the first PLACEMENTS_MAX_ROWS objects only; page through the layout if a map ever holds more.
    int n = *g_map && g_layout_loaded ? (g_layout_count < PLACEMENTS_MAX_ROWS ? g_layout_count : PLACEMENTS_MAX_ROWS) : 0;
    for (int i = 0; i < n; i++) {
        PlacementRow *row = &g_view[i];
        row->id = g_layout[i].object.id;
        memcpy(row->item, g_layout[i].object.item, sizeof(row->item));
        memcpy(row->position, g_layout[i].object.position, sizeof(row->position));
        row->state = i == g_inflight ? 2 : g_layout[i].entity ? 1 : 0;
    }
    g_view_count = n;
    __sync_lock_release(&g_view_lock);
}

static int layout_index(uint64_t id) {
    for (int i = 0; i < g_layout_count; i++)
        if (g_layout[i].object.id == id)
            return i;
    return -1;
}

uint64_t placements_edit(uint64_t id, const SaveDbPlacedObject *object) {
    int i = id ? layout_index(id) : -1;
    SaveDbPlacedObject o;
    if (object) {
        o = *object;
        o.id = id ? id : g_next_id;
        strcpy(o.map, g_map);
    }
    uint32_t hash = object ? cosmetics_build_kit_hash(o.item) : 0;
    if (g_edit.state || session_objects_owns_world() || !g_layout_loaded || !g_layout_manager ||
        g_layout_manager != g_ready_manager || g_send_ready || g_inflight >= 0 || !g_tick_installed || !g_server_create ||
        !g_server_delete || (!object && i < 0) || (object && (!hash || !valid_object(&o))) ||
        (object && i < 0 && g_layout_count == SAVE_DB_MAX_PLACED_PER_MAP))
        return 0;
    if (object && !id)
        g_next_id++;
    else if (object && o.id >= g_next_id)
        g_next_id = o.id + 1;
    g_edit_id = object ? o.id : id;
    g_edit_keeps = object != NULL;
    if (object)
        g_edit_object = o;
    g_edit.manager = g_layout_manager;
    g_edit.entity = i >= 0 ? g_layout[i].entity : 0;
    g_edit.create = object != NULL;
    g_edit.created = 0;
    g_edit.deleted = 0;
    if (object) {
        g_edit.pose.hash = hash;
        memcpy(g_edit.pose.position, o.position, sizeof(o.position));
        memcpy(g_edit.pose.rotation, o.rotation, sizeof(o.rotation));
    }
    __sync_synchronize();
    g_edit.state = 1;
    return g_edit_id;
}

int placements_edit_busy(void) { return g_edit.state != 0; }

// Client tick: the edit the placement tick ran, into the layout. A failed create keeps the object (entity 0): the restore
// sends it again.
static void finish_edit(void) {
    if (g_edit.state != 2)
        return;
    __sync_synchronize();
    g_edit.state = 0;
    int i = layout_index(g_edit_id);
    rs_log("OrbiSkate: [+%lu ms] park editor: object %llu %s: delete %d, create entity 0x%llx", elapsed_ms(),
           (unsigned long long)g_edit_id, g_edit_keeps ? "replaced" : "deleted", g_edit.deleted,
           (unsigned long long)g_edit.created);
    if (g_edit.deleted < 0 || !*g_map || !g_layout_loaded)
        return; // the table could not be read: nothing changed
    if (!g_edit_keeps) {
        if (i < 0)
            return;
        memmove(&g_layout[i], &g_layout[i + 1], (size_t)(g_layout_count - i - 1) * sizeof(g_layout[0]));
        g_layout_count--;
    } else {
        if (i < 0) {
            if (g_layout_count == SAVE_DB_MAX_PLACED_PER_MAP)
                return;
            i = g_layout_count++;
        }
        g_layout[i].object = g_edit_object;
        g_layout[i].entity = g_edit.created;
        g_layout[i].restore_tried = g_edit.created != 0;
    }
    save_layout();
}

int placements_layout(SaveDbPlacedObject *out, uint64_t *entities, int max) {
    if (!*g_map || !g_layout_loaded)
        return -1;
    int n = g_layout_count < max ? g_layout_count : max;
    for (int i = 0; i < n; i++) {
        out[i] = g_layout[i].object;
        entities[i] = g_layout[i].entity;
    }
    return n;
}

// Client tick: the map's saved layout once per map, the queued messages, then the restore.
void update_placements(uint64_t client) {
    if (!g_message_installed || !g_apply_installed)
        return;
    char level[160] = "", lm[160] = "";
    read_cstr(*(const volatile uint64_t *)(client + ADDR_CLIENT_DESCRIPTION + 0x10), level, sizeof(level));
    read_cstr(*(const volatile uint64_t *)(client + ADDR_CLIENT_DESCRIPTION + 0x20), lm, sizeof(lm));
    const char *map = *map_key(lm) ? map_key(lm) : map_key(level);
    if (strcmp(map, g_map) != 0) {
        strcpy(g_map, map);
        g_layout_count = g_layout_loaded = 0;
        g_layout_manager = 0;
        g_inflight = -1;
    }
    session_objects_tick();
    finish_edit();
    if (*g_map && !g_layout_loaded) {
        static SaveDbPlacedObject saved[SAVE_DB_MAX_PLACED_PER_MAP];
        int n = save_db_placed_objects(g_map, saved, SAVE_DB_MAX_PLACED_PER_MAP);
        if (n < 0)
            return; // save still loading: the queue waits
        g_layout_loaded = 1;
        g_next_id = 1;
        for (int i = 0; i < n; i++) {
            g_layout[i].object = saved[i];
            g_layout[i].entity = g_layout[i].restore_tried = 0;
            if (saved[i].id >= g_next_id)
                g_next_id = saved[i].id + 1;
        }
        g_layout_count = n;
        rs_log("OrbiSkate: [+%lu ms] placements: map '%s', %d saved object(s)", elapsed_ms(), g_map, n);
    }
    drain_queue(level, lm);
    if (*g_map && g_layout_loaded) {
        handle_request();
        restore_next();
        drain_queue(level, lm); // a synchronous create's apply
    }
    publish_view();
}

int placements_take_spawned(PlacementPose *poses, uint64_t *entities, int max) {
    int n = 0;
    g_send_ready = 0; // a restore still queued would come back as a session edit
    g_inflight = -1;
    for (int i = 0; i < g_layout_count; i++) {
        g_layout[i].restore_tried = 1;
        if (!g_layout[i].entity || n == max)
            continue;
        poses[n].hash = cosmetics_build_kit_hash(g_layout[i].object.item);
        memcpy(poses[n].position, g_layout[i].object.position, sizeof(poses[n].position));
        memcpy(poses[n].rotation, g_layout[i].object.rotation, sizeof(poses[n].rotation));
        entities[n++] = g_layout[i].entity;
        g_layout[i].entity = 0; // the session has it now: an explicit delete must not drop it from the save
    }
    return n;
}

void placements_restore_again(void) {
    for (int i = 0; i < g_layout_count; i++)
        g_layout[i].entity = g_layout[i].restore_tried = 0;
    g_inflight = -1;
    g_send_ready = 0;
    g_manager_since = sceKernelGetProcessTime();
    rs_log("OrbiSkate: [+%lu ms] placements: '%s' saved layout restored again (%d object(s))", elapsed_ms(), g_map, g_layout_count);
}

const char *placements_map(void) { return g_map; }

void hook_placements(void) {
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x278  (20 bytes, no RIP use)
    static const uint8_t message_displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                                  0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x78, 0x02, 0x00, 0x00};
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0xdf8  (20 bytes, no RIP use)
    static const uint8_t tick_displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                               0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xf8, 0x0d, 0x00, 0x00};
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0xd8  (20 bytes, no RIP use)
    static const uint8_t apply_displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                                0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xd8, 0x00, 0x00, 0x00};
    if (!cfg_enabled("local_placements") && !cfg_enabled("log_placements")) {
        rs_log("OrbiSkate: placements disabled (local_placements=0, log_placements=0)");
        return;
    }
    if (cfg_enabled("local_placements"))
        install_logging_hook("local_placements", "placement_apply", &g_apply_detour, (void *)apply_hook,
                             apply_displaced, sizeof(apply_displaced), &g_apply_installed);
    if (cfg_enabled("local_placements")) {
        g_server_create = (server_create_fn)checked_function("placement_server_create");
        g_server_delete = (server_delete_fn)checked_function("placement_server_delete");
        install_logging_hook("local_placements", "placement_tick", &g_tick_detour, (void *)tick_hook, tick_displaced,
                             sizeof(tick_displaced), &g_tick_installed);
    }
    install_logging_hook(cfg_enabled("local_placements") ? "local_placements" : "log_placements", "placement_message",
                         &g_message_detour, (void *)message_hook, message_displaced, sizeof(message_displaced),
                         &g_message_installed);
}
#else
void hook_placements(void) { rs_log("OrbiSkate: placements: no address for this game version"); }
void update_placements(uint64_t client) {}
uint64_t placements_create(uint64_t manager, const PlacementPose *pose) { return 0; }
int placements_delete(uint64_t manager, const uint64_t *entities, int count) { return 0; }
int placements_take_spawned(PlacementPose *poses, uint64_t *entities, int max) { return 0; }
void placements_restore_again(void) {}
const char *placements_map(void) { return ""; }
int placements_live_sync(void) { return 0; }
int placements_rows(PlacementRow *out, int max) { return 0; }
int placements_request(uint64_t id, int op) { return 0; }
uint64_t placements_edit(uint64_t id, const SaveDbPlacedObject *object) { return 0; }
int placements_edit_busy(void) { return 0; }
int placements_layout(SaveDbPlacedObject *out, uint64_t *entities, int max) { return -1; }
#endif
