// SPDX-License-Identifier: GPL-3.0-or-later

#include "features/profile/save_db_internal.h"

// ---- Placed objects (ReSkate's objects.sqlite3: Extension/Objects/placements_store.cpp, placement_database.cpp) ----
// One layout per map; a change replaces the map's whole layout, as ReSkate's PlacementStore::replace_map.
// ponytail: object scales (ReSkate's object_scales extension) are not kept: the native recipe has none.

#define RS_PLACEMENTS_TMP RS_PLACEMENTS_DB_PATH ".new"
#define RS_MAX_MAPS 8

// Verbatim from reference/ReSkate/Extension/Profile/database_schema.cpp (placement_definitions).
static const char *const RS_PLACEMENT_TABLES[] = {
    "CREATE TABLE placement_meta(id INTEGER PRIMARY KEY CHECK(id=1),revision TEXT NOT NULL,document_schema INTEGER NOT NULL CHECK(document_schema=1)) STRICT;",
    "CREATE TABLE maps(map_id TEXT PRIMARY KEY NOT NULL) STRICT, WITHOUT ROWID;",
    "CREATE TABLE placed_objects(map_id TEXT NOT NULL,object_id TEXT NOT NULL,sort_order INTEGER NOT NULL CHECK(sort_order BETWEEN 0 AND 1023),item_id TEXT NOT NULL,x REAL NOT NULL,y REAL NOT NULL,z REAL NOT NULL,qx REAL NOT NULL,qy REAL NOT NULL,qz REAL NOT NULL,qw REAL NOT NULL,PRIMARY KEY(map_id,object_id),FOREIGN KEY(map_id) REFERENCES maps(map_id) ON DELETE CASCADE DEFERRABLE INITIALLY DEFERRED) STRICT, WITHOUT ROWID;",
    "CREATE TABLE placement_extensions(section TEXT PRIMARY KEY NOT NULL,value_json TEXT NOT NULL CHECK(json_valid(value_json))) STRICT, WITHOUT ROWID;",
};
#define RS_PLACEMENT_TABLE_COUNT (int)(sizeof(RS_PLACEMENT_TABLES) / sizeof(RS_PLACEMENT_TABLES[0]))

static SaveDbPlacedObject g_placed[SAVE_DB_MAX_PLACED];
static int g_placed_count;
static char g_dirty_maps[RS_MAX_MAPS][16];
static int g_dirty_count;
static volatile int g_placements_state; // 0 loading, 1 loaded, -1 no database

static int valid_map(const char *map) { return map && map[0] && strlen(map) < sizeof(g_dirty_maps[0]) && valid_id(map); }

int save_db_placed_objects(const char *map, SaveDbPlacedObject *out, int max) {
    if (g_placements_state != 1)
        return g_placements_state ? 0 : -1;
    int n = 0;
    events_lock();
    for (int i = 0; i < g_placed_count && n < max; i++)
        if (strcmp(g_placed[i].map, map) == 0)
            out[n++] = g_placed[i];
    events_unlock();
    return n;
}

int save_db_set_placed_objects(const char *map, const SaveDbPlacedObject *objects, int count) {
    if (g_placements_state != 1 || !valid_map(map) || count < 0 || count > SAVE_DB_MAX_PLACED_PER_MAP)
        return 0;
    int kept = 1;
    events_lock();
    int others = 0;
    for (int i = 0; i < g_placed_count; i++)
        others += strcmp(g_placed[i].map, map) != 0;
    int d = 0;
    while (d < g_dirty_count && strcmp(g_dirty_maps[d], map) != 0)
        d++;
    if (others + count > SAVE_DB_MAX_PLACED || d == RS_MAX_MAPS) {
        kept = 0;
    } else {
        int n = 0;
        for (int i = 0; i < g_placed_count; i++)
            if (strcmp(g_placed[i].map, map) != 0)
                g_placed[n++] = g_placed[i];
        for (int i = 0; i < count; i++) {
            g_placed[n] = objects[i];
            strcpy(g_placed[n++].map, map);
        }
        g_placed_count = n;
        if (d == g_dirty_count)
            strcpy(g_dirty_maps[g_dirty_count++], map);
    }
    events_unlock();
    return kept;
}

static void load_placed_objects(sqlite3 *db) {
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "SELECT map_id,object_id,item_id,x,y,z,qx,qy,qz,qw FROM placed_objects ORDER BY map_id,sort_order",
                           -1, &st, NULL) != SQLITE_OK) {
        rs_log("OrbiSkate: save db: cannot read placed_objects: %s", sqlite3_errmsg(db));
        return;
    }
    int skipped = 0;
    events_lock();
    while (sqlite3_step(st) == SQLITE_ROW) {
        const char *map = (const char *)sqlite3_column_text(st, 0), *id = (const char *)sqlite3_column_text(st, 1),
                   *item = (const char *)sqlite3_column_text(st, 2);
        SaveDbPlacedObject *o = &g_placed[g_placed_count];
        if (g_placed_count == SAVE_DB_MAX_PLACED || !valid_map(map) || !id || !item || strlen(item) >= sizeof(o->item)) {
            skipped++;
            continue;
        }
        strcpy(o->map, map);
        strcpy(o->item, item);
        o->id = strtoull(id, NULL, 10);
        for (int i = 0; i < 3; i++)
            o->position[i] = (float)sqlite3_column_double(st, 3 + i);
        for (int i = 0; i < 4; i++)
            o->rotation[i] = (float)sqlite3_column_double(st, 6 + i);
        g_placed_count++;
    }
    int n = g_placed_count;
    events_unlock();
    sqlite3_finalize(st);
    rs_log("OrbiSkate: save db: %d placed object(s) loaded, %d skipped", n, skipped);
}

// Rewrites one map's layout and bumps the revision in one transaction, as ReSkate's replace_map commit.
static int write_map(sqlite3 *db, const char *map, const SaveDbPlacedObject *objects, int count) {
    sqlite3_stmt *del = NULL, *add = NULL, *ins = NULL;
    int ok = sdb_exec(db, "BEGIN IMMEDIATE") &&
             sqlite3_prepare_v2(db, "DELETE FROM placed_objects WHERE map_id=?1", -1, &del, NULL) == SQLITE_OK &&
             sqlite3_prepare_v2(db, "INSERT OR IGNORE INTO maps VALUES(?1)", -1, &add, NULL) == SQLITE_OK &&
             sqlite3_prepare_v2(db, "INSERT INTO placed_objects VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11)", -1, &ins,
                                NULL) == SQLITE_OK;
    if (ok) {
        sqlite3_bind_text(del, 1, map, -1, SQLITE_STATIC);
        sqlite3_bind_text(add, 1, map, -1, SQLITE_STATIC);
        ok = sqlite3_step(del) == SQLITE_DONE && sqlite3_step(add) == SQLITE_DONE;
    }
    for (int i = 0; ok && i < count; i++) {
        char id[24];
        snprintf(id, sizeof(id), "%llu", (unsigned long long)objects[i].id);
        sqlite3_reset(ins);
        sqlite3_bind_text(ins, 1, map, -1, SQLITE_STATIC);
        sqlite3_bind_text(ins, 2, id, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(ins, 3, i);
        sqlite3_bind_text(ins, 4, objects[i].item, -1, SQLITE_STATIC);
        for (int k = 0; k < 3; k++)
            sqlite3_bind_double(ins, 5 + k, objects[i].position[k]);
        for (int k = 0; k < 4; k++)
            sqlite3_bind_double(ins, 8 + k, objects[i].rotation[k]);
        ok = sqlite3_step(ins) == SQLITE_DONE;
    }
    sqlite3_finalize(del);
    sqlite3_finalize(add);
    sqlite3_finalize(ins);
    ok = ok && sdb_exec(db, "UPDATE placement_meta SET revision=CAST(CAST(revision AS INTEGER)+1 AS TEXT) WHERE id=1") &&
         sdb_exec(db, "COMMIT");
    if (!ok)
        sdb_exec(db, "ROLLBACK");
    return ok;
}

static void flush_placed_objects(sqlite3 *db) {
    static SaveDbPlacedObject objects[SAVE_DB_MAX_PLACED_PER_MAP];
    for (;;) {
        char map[16];
        int count = 0;
        events_lock();
        if (!g_dirty_count) {
            events_unlock();
            return;
        }
        strcpy(map, g_dirty_maps[--g_dirty_count]);
        for (int i = 0; i < g_placed_count && count < SAVE_DB_MAX_PLACED_PER_MAP; i++)
            if (strcmp(g_placed[i].map, map) == 0)
                objects[count++] = g_placed[i];
        events_unlock();
        if (!write_map(db, map, objects, count)) {
            rs_log("OrbiSkate: save db: placements of '%s' not saved, retrying: %s", map, sqlite3_errmsg(db));
            events_lock();
            if (g_dirty_count < RS_MAX_MAPS)
                strcpy(g_dirty_maps[g_dirty_count++], map);
            events_unlock();
            return;
        }
        rs_log("OrbiSkate: save db: placements of '%s' saved (%d object(s))", map, count);
    }
}

// Save thread only. Opens (or creates) objects.sqlite3 and loads it; NULL without a usable database.
sqlite3 *open_placements(void) {
    int32_t fd = sceKernelOpen(RS_PLACEMENTS_DB_PATH, RS_O_RDONLY, 0);
    if (fd >= 0)
        sceKernelClose(fd);
    else if (!sdb_create(RS_PLACEMENTS_DB_PATH, RS_PLACEMENTS_TMP, "placements", RS_PLACEMENT_TABLES,
                         RS_PLACEMENT_TABLE_COUNT, "INSERT INTO placement_meta VALUES(1,'0',1);"))
        goto fail;
    sqlite3 *db = sdb_verify(RS_PLACEMENTS_DB_PATH, "placements", RS_PLACEMENT_TABLE_COUNT)
                      ? open_db(RS_PLACEMENTS_DB_PATH, SQLITE_OPEN_READWRITE)
                      : NULL;
    if (!db || !sdb_exec(db, "PRAGMA foreign_keys=ON; PRAGMA journal_mode=DELETE; PRAGMA synchronous=EXTRA;")) {
        sqlite3_close(db);
        goto fail;
    }
    load_placed_objects(db);
    g_placements_state = 1;
    return db;
fail:
    g_placements_state = -1;
    return NULL;
}

void flush_placements(sqlite3 *db) {
    if (db)
        flush_placed_objects(db);
}
