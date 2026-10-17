// SPDX-License-Identifier: GPL-3.0-or-later
//
// Local save database. SQLite is built from reference/ReSkate/External/sqlite/sqlite3.c with
// SQLITE_OS_OTHER: this file supplies the OS layer (a VFS over sceKernel* file calls) and the
// database setup, ported from ReSkate's Engine/Core/Storage/save_database.cpp.
//
// SQLite is built single-threaded (SQLITE_THREADSAFE=0): only the save thread may call it.

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <orbis/libkernel.h>
#include <sqlite3.h>

#include "features/profile/save_db.h"
#include "plugin/log.h"

#define RS_SAVE_DIR "/data/OrbiSkate"
#define RS_SAVE_TMP RS_SAVE_DB_PATH ".new"
#define RS_SAVE_STACK_SIZE (256u * 1024u)
// FreeBSD open flags and sceKernel error code.
#define RS_O_RDONLY 0x0000
#define RS_O_RDWR 0x0002
#define RS_O_CREAT 0x0200
#define RS_O_EXCL 0x0800
#define RS_SEEK_END 2
#define RS_KERNEL_ENOENT ((int32_t)0x80020002)

// ---- VFS -------------------------------------------------------------------------------------

typedef struct {
    sqlite3_file base;
    int32_t fd;
} RsFile;

static int rs_close(sqlite3_file *f) {
    sceKernelClose(((RsFile *)f)->fd);
    return SQLITE_OK;
}

static int rs_read(sqlite3_file *f, void *buf, int amt, sqlite3_int64 off) {
    int32_t fd = ((RsFile *)f)->fd;
    int done = 0;
    while (done < amt) {
        int64_t n = (int64_t)sceKernelPread(fd, (char *)buf + done, (size_t)(amt - done), off + done);
        if (n < 0)
            return SQLITE_IOERR_READ;
        if (n == 0)
            break;
        done += (int)n;
    }
    if (done == amt)
        return SQLITE_OK;
    memset((char *)buf + done, 0, (size_t)(amt - done)); // SQLite requires the unread tail zeroed
    return SQLITE_IOERR_SHORT_READ;
}

static int rs_write(sqlite3_file *f, const void *buf, int amt, sqlite3_int64 off) {
    int32_t fd = ((RsFile *)f)->fd;
    int done = 0;
    while (done < amt) {
        int64_t n = (int64_t)sceKernelPwrite(fd, (const char *)buf + done, (size_t)(amt - done), off + done);
        if (n <= 0)
            return SQLITE_IOERR_WRITE;
        done += (int)n;
    }
    return SQLITE_OK;
}

static int rs_truncate(sqlite3_file *f, sqlite3_int64 size) {
    return sceKernelFtruncate(((RsFile *)f)->fd, size) < 0 ? SQLITE_IOERR_TRUNCATE : SQLITE_OK;
}

static int rs_sync(sqlite3_file *f, int flags) {
    return sceKernelFsync(((RsFile *)f)->fd) < 0 ? SQLITE_IOERR_FSYNC : SQLITE_OK;
}

static int rs_file_size(sqlite3_file *f, sqlite3_int64 *size) {
    off_t n = sceKernelLseek(((RsFile *)f)->fd, 0, RS_SEEK_END);
    if (n < 0)
        return SQLITE_IOERR_FSTAT;
    *size = n;
    return SQLITE_OK;
}

// ponytail: no file locking, the save thread is the only SQLite user on the console.
static int rs_lock(sqlite3_file *f, int level) { return SQLITE_OK; }
static int rs_check_reserved(sqlite3_file *f, int *out) {
    *out = 0;
    return SQLITE_OK;
}
static int rs_file_control(sqlite3_file *f, int op, void *arg) { return SQLITE_NOTFOUND; }
static int rs_sector_size(sqlite3_file *f) { return 4096; }
static int rs_device_characteristics(sqlite3_file *f) { return 0; }

static const sqlite3_io_methods RS_IO = {
    .iVersion = 1,
    .xClose = rs_close,
    .xRead = rs_read,
    .xWrite = rs_write,
    .xTruncate = rs_truncate,
    .xSync = rs_sync,
    .xFileSize = rs_file_size,
    .xLock = rs_lock,
    .xUnlock = rs_lock,
    .xCheckReservedLock = rs_check_reserved,
    .xFileControl = rs_file_control,
    .xSectorSize = rs_sector_size,
    .xDeviceCharacteristics = rs_device_characteristics,
};

static int rs_open(sqlite3_vfs *vfs, sqlite3_filename name, sqlite3_file *f, int flags, int *out_flags) {
    f->pMethods = NULL;
    if (!name) // temporary files stay in memory (SQLITE_TEMP_STORE=3)
        return SQLITE_CANTOPEN;
    int32_t oflags = (flags & SQLITE_OPEN_READWRITE) ? RS_O_RDWR : RS_O_RDONLY;
    if (flags & SQLITE_OPEN_CREATE)
        oflags |= RS_O_CREAT;
    if (flags & SQLITE_OPEN_EXCLUSIVE)
        oflags |= RS_O_EXCL;
    int32_t fd = sceKernelOpen(name, oflags, 0666);
    if (fd < 0)
        return SQLITE_CANTOPEN;
    ((RsFile *)f)->fd = fd;
    f->pMethods = &RS_IO;
    if (out_flags)
        *out_flags = flags;
    return SQLITE_OK;
}

static int rs_delete(sqlite3_vfs *vfs, const char *name, int sync_dir) {
    int32_t r = sceKernelUnlink(name);
    if (r == RS_KERNEL_ENOENT)
        return SQLITE_IOERR_DELETE_NOENT;
    return r < 0 ? SQLITE_IOERR_DELETE : SQLITE_OK;
}

static int rs_access(sqlite3_vfs *vfs, const char *name, int what, int *out) {
    int32_t fd = sceKernelOpen(name, what == SQLITE_ACCESS_READWRITE ? RS_O_RDWR : RS_O_RDONLY, 0);
    *out = fd >= 0;
    if (fd >= 0)
        sceKernelClose(fd);
    return SQLITE_OK;
}

static int rs_full_pathname(sqlite3_vfs *vfs, const char *name, int n, char *out) {
    sqlite3_snprintf(n, out, "%s", name); // every path we pass is absolute
    return SQLITE_OK;
}

static int rs_randomness(sqlite3_vfs *vfs, int n, char *out) {
    uint64_t x = sceKernelGetProcessTime() | 1;
    for (int i = 0; i < n; i++) {
        x ^= x << 13, x ^= x >> 7, x ^= x << 17;
        out[i] = (char)x;
    }
    return n;
}

static int rs_sleep(sqlite3_vfs *vfs, int us) {
    sceKernelUsleep((uint32_t)us);
    return us;
}

static int rs_current_time(sqlite3_vfs *vfs, double *out) {
    OrbisKernelTimeval tv;
    sceKernelGettimeofday(&tv);
    *out = 2440587.5 + ((double)tv.tv_sec + tv.tv_usec / 1e6) / 86400.0; // Julian day
    return SQLITE_OK;
}

// No xDl* entries: extension loading is compiled out (SQLITE_OMIT_LOAD_EXTENSION).
static sqlite3_vfs RS_VFS = {
    .iVersion = 1,
    .szOsFile = sizeof(RsFile),
    .mxPathname = 512,
    .zName = "orbis",
    .xOpen = rs_open,
    .xDelete = rs_delete,
    .xAccess = rs_access,
    .xFullPathname = rs_full_pathname,
    .xRandomness = rs_randomness,
    .xSleep = rs_sleep,
    .xCurrentTime = rs_current_time,
};

int sqlite3_os_init(void) { return sqlite3_vfs_register(&RS_VFS, 1); }
int sqlite3_os_end(void) { return SQLITE_OK; }

// ---- Schema ----------------------------------------------------------------------------------

// Verbatim from reference/ReSkate/Extension/Profile/database_schema.cpp (profile_definitions)
// and Engine/Core/Storage/save_database.cpp (metadata, application_id, user_version).
static const char *const RS_PROFILE_TABLES[] = {
    "CREATE TABLE profile_meta(id INTEGER PRIMARY KEY CHECK(id=1),revision TEXT NOT NULL,defaults_version INTEGER NOT NULL CHECK(defaults_version BETWEEN 0 AND 4294967295),neighborhood_rank_cap INTEGER NOT NULL CHECK(neighborhood_rank_cap BETWEEN 1 AND 10000),document_schema INTEGER NOT NULL CHECK(document_schema=1)) STRICT;",
    "CREATE TABLE player_settings(scope TEXT NOT NULL,name TEXT NOT NULL,value_json TEXT NOT NULL CHECK(json_valid(value_json)),PRIMARY KEY(scope,name)) STRICT, WITHOUT ROWID;",
    "CREATE TABLE inventory(kind TEXT NOT NULL CHECK(kind IN ('cosmetic','object')),item_id TEXT NOT NULL,owned INTEGER NOT NULL CHECK(owned IN (0,1)),PRIMARY KEY(kind,item_id)) STRICT, WITHOUT ROWID;",
    "CREATE TABLE cosmetic_loadouts(preset_id TEXT PRIMARY KEY NOT NULL,recipe_format INTEGER NOT NULL CHECK(recipe_format=1),recipes_json TEXT NOT NULL CHECK(json_valid(recipes_json)),extensions_json TEXT NOT NULL CHECK(json_valid(extensions_json))) STRICT, WITHOUT ROWID;",
    "CREATE TABLE player_card(id INTEGER PRIMARY KEY CHECK(id=1),recipe_format INTEGER NOT NULL CHECK(recipe_format=1),recipes_json TEXT NOT NULL CHECK(json_valid(recipes_json)),extensions_json TEXT NOT NULL CHECK(json_valid(extensions_json))) STRICT;",
    "CREATE TABLE quests(quest_id TEXT PRIMARY KEY NOT NULL,state INTEGER NOT NULL CHECK(state BETWEEN 0 AND 6)) STRICT, WITHOUT ROWID;",
    "CREATE TABLE play_events(event_id TEXT PRIMARY KEY NOT NULL,context TEXT NOT NULL,timestamp TEXT NOT NULL,event_count INTEGER NOT NULL CHECK(event_count BETWEEN 0 AND 2147483647)) STRICT, WITHOUT ROWID;",
    "CREATE TABLE entitlements(entitlement_id TEXT PRIMARY KEY NOT NULL,owned INTEGER NOT NULL CHECK(owned IN (0,1))) STRICT, WITHOUT ROWID;",
    "CREATE TABLE neighborhood_ranks(neighborhood_id TEXT PRIMARY KEY NOT NULL,rank INTEGER NOT NULL CHECK(rank BETWEEN 0 AND 10000)) STRICT, WITHOUT ROWID;",
    "CREATE TABLE rip_score(id INTEGER PRIMARY KEY CHECK(id=1),score INTEGER NOT NULL CHECK(score>=0),cap INTEGER NOT NULL CHECK(cap BETWEEN 1 AND 1000000000 AND score<=cap),level INTEGER NOT NULL CHECK(level BETWEEN 1 AND 10000),extensions_json TEXT NOT NULL CHECK(json_valid(extensions_json))) STRICT;",
    "CREATE TABLE challenge_progress(challenge_id TEXT PRIMARY KEY NOT NULL,attempt INTEGER NOT NULL CHECK(attempt BETWEEN 1 AND 4294967295),extensions_json TEXT NOT NULL CHECK(json_valid(extensions_json))) STRICT, WITHOUT ROWID;",
    "CREATE TABLE challenge_goals(challenge_id TEXT NOT NULL,goal_id TEXT NOT NULL,sort_order INTEGER NOT NULL CHECK(sort_order BETWEEN 0 AND 255),PRIMARY KEY(challenge_id,goal_id),FOREIGN KEY(challenge_id) REFERENCES challenge_progress(challenge_id) ON DELETE CASCADE DEFERRABLE INITIALLY DEFERRED) STRICT, WITHOUT ROWID;",
    "CREATE TABLE challenge_receipts(challenge_id TEXT PRIMARY KEY NOT NULL,attempt INTEGER NOT NULL CHECK(attempt BETWEEN 1 AND 4294967295),status TEXT NOT NULL CHECK(status='committed'),goals_json TEXT NOT NULL CHECK(json_valid(goals_json)),grants_json TEXT NOT NULL CHECK(json_valid(grants_json)),extensions_json TEXT NOT NULL CHECK(json_valid(extensions_json)),FOREIGN KEY(challenge_id) REFERENCES challenge_progress(challenge_id) ON DELETE CASCADE DEFERRABLE INITIALLY DEFERRED) STRICT, WITHOUT ROWID;",
    "CREATE TABLE catalog_entries(catalog TEXT NOT NULL CHECK(catalog IN ('cosmetic','object','challenge')),item_id TEXT NOT NULL,definition_json TEXT NOT NULL CHECK(json_valid(definition_json)),PRIMARY KEY(catalog,item_id)) STRICT, WITHOUT ROWID;",
    "CREATE TABLE profile_extensions(section TEXT PRIMARY KEY NOT NULL,value_json TEXT NOT NULL CHECK(json_valid(value_json))) STRICT, WITHOUT ROWID;",
};
#define RS_PROFILE_TABLE_COUNT (int)(sizeof(RS_PROFILE_TABLES) / sizeof(RS_PROFILE_TABLES[0]))
#define RS_APPLICATION_ID 0x52534b54 // "RSKT", as ReSkate

#define RS_DEFAULTS_VERSION 20
// Generated from reference/ReSkate/config/defaults (progress.json, options.json, profile.json), defaults_version 20.
static const char RS_DEFAULTS_SQL[] =
    "INSERT OR IGNORE INTO profile_meta VALUES(1,'0',0,10,1);"
    "INSERT OR IGNORE INTO play_events VALUES('Ent_Intro_Q01_Set:start','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('Ent_Intro_Q01_Set:complete','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('Ent_Intro_Q02_Set:start','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('Ent_Intro_Q02_Set:complete','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('Ent_Intro_Q02_LineChallenge:start','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('Ent_Intro_Q02_LineChallenge:complete','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('StoreOnboardingSet:start','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('StoreOnboardingSet:complete','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('CRASOnboardingSet:start','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('CRASOnboardingSet:complete','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('QuestSelectionOnboardingSet:start','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('QuestSelectionOnboardingSet:complete','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('FirstQuestCompletedOnboardingSet:start','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('FirstQuestCompletedOnboardingSet:complete','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('SecondQuestCompletedOnboardingSet:start','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('SecondQuestCompletedOnboardingSet:complete','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('RankUp_1_OnboardingSet:start','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('RankUp_1_OnboardingSet:complete','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('RankUpOnboardingSet:start','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('RankUpOnboardingSet:complete','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('RankUnlockedOnboardingSet:start','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('RankUnlockedOnboardingSet:complete','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('SteeringCourse:start','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('SteeringCourse:complete','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('OllieCourse:start','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('OllieCourse:complete','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('GrindCourse:start','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('GrindCourse:complete','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('FlipTrickCourse:start','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('FlipTrickCourse:complete','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('GoToCity:start','','0',1);"
    "INSERT OR IGNORE INTO play_events VALUES('GoToCity:complete','','0',1);"
    "INSERT OR IGNORE INTO quests VALUES('Ent_Intro_Q03_A',5);"
    "INSERT OR IGNORE INTO quests VALUES('Ent_Intro_Q03_B',5);"
    "INSERT OR IGNORE INTO player_settings VALUES('options','DisableFTUE','true');"
    "INSERT OR IGNORE INTO player_settings VALUES('options','ReSkate.UnlockNeighborhoods','true');"
    "INSERT OR IGNORE INTO player_settings VALUES('options','ReSkate.UnlockPresetSlots','true');"
    "INSERT OR IGNORE INTO player_settings VALUES('options','ReSkate.MaxNeighborhoodRanks','true');"
    "INSERT OR IGNORE INTO player_settings VALUES('options','ReSkate.UnlockBusStops','true');"
    "INSERT OR IGNORE INTO player_settings VALUES('options','ReSkate.UnlockCosmetics','true');"
    "INSERT OR IGNORE INTO player_settings VALUES('options','ReSkate.UnlockObjects','true');"
    "INSERT OR IGNORE INTO rip_score VALUES(1,100000,100000,100,'{}');"
    "UPDATE profile_meta SET defaults_version=20 WHERE defaults_version<20;"
    ;

// ---- Database --------------------------------------------------------------------------------

static int exec(sqlite3 *db, const char *sql) {
    char *err = NULL;
    int rc = sqlite3_exec(db, sql, NULL, NULL, &err);
    if (rc != SQLITE_OK)
        rs_log("OrbiSkate: save db: %s (%.60s)", err ? err : sqlite3_errstr(rc), sql);
    sqlite3_free(err);
    return rc == SQLITE_OK;
}

// Runs a one-row, one-column query. Returns its integer (or 1 if text equals `text`), -1 on error.
static int64_t query(sqlite3 *db, const char *sql, const char *text) {
    sqlite3_stmt *st = NULL;
    int64_t v = -1;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW)
        v = text ? strcmp((const char *)sqlite3_column_text(st, 0) ?: "", text) == 0 : sqlite3_column_int64(st, 0);
    else
        rs_log("OrbiSkate: save db: %s (%s)", sqlite3_errmsg(db), sql);
    sqlite3_finalize(st);
    return v;
}

static sqlite3 *open_db(const char *path, int flags) {
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(path, &db, flags, NULL) != SQLITE_OK) {
        rs_log("OrbiSkate: save db: cannot open %s: %s", path, db ? sqlite3_errmsg(db) : "out of memory");
        sqlite3_close(db);
        return NULL;
    }
    sqlite3_extended_result_codes(db, 1);
    return db;
}

// Builds an empty database next to the target, then renames it, as ReSkate's initialize().
// A crash leaves only RS_SAVE_TMP, which the next attempt deletes.
static int create_db(void) {
    sceKernelUnlink(RS_SAVE_TMP);
    sceKernelUnlink(RS_SAVE_TMP "-journal");
    sqlite3 *db = open_db(RS_SAVE_TMP, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
    if (!db)
        return 0;
    int ok = exec(db, "PRAGMA foreign_keys=ON; PRAGMA journal_mode=DELETE; PRAGMA synchronous=EXTRA;"
                      "BEGIN IMMEDIATE; PRAGMA application_id=1381190484; PRAGMA user_version=1;"
                      "CREATE TABLE metadata(key TEXT PRIMARY KEY NOT NULL,value TEXT NOT NULL) STRICT, WITHOUT ROWID;"
                      "INSERT INTO metadata VALUES('kind','profile');");
    for (int i = 0; ok && i < RS_PROFILE_TABLE_COUNT; i++)
        ok = exec(db, RS_PROFILE_TABLES[i]);
    ok = ok && exec(db, "COMMIT");
    sqlite3_close(db);
    if (ok && sceKernelRename(RS_SAVE_TMP, RS_SAVE_DB_PATH) < 0) {
        rs_log("OrbiSkate: save db: cannot rename %s", RS_SAVE_TMP);
        ok = 0;
    }
    return ok;
}

// Same checks as ReSkate's verify(), plus the table count.
static int verify_db(void) {
    sqlite3 *db = open_db(RS_SAVE_DB_PATH, SQLITE_OPEN_READWRITE);
    if (!db)
        return 0;
    int64_t app = query(db, "PRAGMA application_id", NULL);
    int64_t ver = query(db, "PRAGMA user_version", NULL);
    int64_t kind = query(db, "SELECT value FROM metadata WHERE key='kind'", "profile");
    int64_t check = query(db, "PRAGMA quick_check(1)", "ok");
    int64_t tables = query(db, "SELECT count(*) FROM sqlite_schema WHERE type='table'", NULL);
    sqlite3_close(db);
    int ok = app == RS_APPLICATION_ID && ver == 1 && kind == 1 && check == 1 && tables == RS_PROFILE_TABLE_COUNT + 1;
    rs_log("OrbiSkate: save db: %s application_id=0x%lx user_version=%ld kind=%ld quick_check=%ld tables=%ld",
           ok ? "OK" : "INVALID, left untouched", (long)app, (long)ver, (long)kind, (long)check, (long)tables);
    return ok;
}

// ReSkate seed_completed_onboarding: the defaults are merged once per defaults version, missing rows only (explicit
// values and resets are kept). Gives a new profile ReSkate's start: onboarding done, intro quests claimed, unlocks.
static void seed_defaults(sqlite3 *db) {
    int64_t version = query(db, "SELECT coalesce((SELECT defaults_version FROM profile_meta),0)", NULL);
    if (version < 0 || version >= RS_DEFAULTS_VERSION)
        return;
    int ok = exec(db, "BEGIN IMMEDIATE") && exec(db, RS_DEFAULTS_SQL) && exec(db, "COMMIT");
    if (!ok)
        exec(db, "ROLLBACK");
    rs_log("OrbiSkate: save db: defaults version %ld -> %d %s", (long)version, RS_DEFAULTS_VERSION,
           ok ? "merged" : "NOT merged");
}

// ---- Play events -----------------------------------------------------------------------------
// In-memory copy of play_events, as ReSkate's Store: loaded once by the save thread, counted up by
// the send hook (game thread), read by the hydration (game thread), written back by the save thread
// once per second (absolute values, only the rows changed since the last write).

#define RS_MAX_EVENTS SAVE_DB_MAX_EVENTS
static struct {
    SaveDbEvent ev;
    uint8_t dirty;
} g_events[RS_MAX_EVENTS];
static int g_event_count;
static volatile int g_events_lock;
static volatile int g_events_state; // 0 loading, 1 loaded, -1 no database
static volatile uint32_t g_events_revision;

static void events_lock(void) {
    while (__sync_lock_test_and_set(&g_events_lock, 1))
        ;
}

static void events_unlock(void) { __sync_lock_release(&g_events_lock); }

void save_db_record_play_event(const char *id) {
    if (g_events_state != 1 || !id[0] || strlen(id) >= sizeof(g_events[0].ev.id))
        return;
    for (const char *c = id; *c; c++)
        if ((unsigned char)*c < 32 || *c == 127)
            return; // same rule as ReSkate identifier()
    int full = 0;
    events_lock();
    int i = 0;
    while (i < g_event_count && strcmp(g_events[i].ev.id, id) != 0)
        i++;
    if (i == RS_MAX_EVENTS) {
        full = 1;
    } else {
        if (i == g_event_count) {
            memset(&g_events[i], 0, sizeof(g_events[i]));
            strcpy(g_events[i].ev.id, id);
            g_event_count++;
        }
        if (g_events[i].ev.count < 2147483647)
            g_events[i].ev.count++;
        g_events[i].dirty = 1;
        g_events_revision++;
    }
    events_unlock();
    if (full)
        rs_log("OrbiSkate: save db: event table full (%d), play event '%s' not saved", RS_MAX_EVENTS, id);
}

int save_db_play_events(SaveDbEvent *out, int max, uint32_t *revision) {
    if (g_events_state == 0)
        return -1;
    events_lock();
    int n = g_event_count < max ? g_event_count : max;
    for (int i = 0; i < n; i++)
        out[i] = g_events[i].ev;
    *revision = g_events_revision;
    events_unlock();
    return n;
}

static void load_play_events(sqlite3 *db) {
    sqlite3_stmt *st = NULL;
    int skipped = 0;
    if (sqlite3_prepare_v2(db, "SELECT event_id,context,timestamp,event_count FROM play_events", -1, &st, NULL) != SQLITE_OK) {
        rs_log("OrbiSkate: save db: cannot read play_events: %s", sqlite3_errmsg(db));
        return;
    }
    events_lock();
    while (sqlite3_step(st) == SQLITE_ROW) {
        const char *id = (const char *)sqlite3_column_text(st, 0);
        const char *ctx = (const char *)sqlite3_column_text(st, 1);
        const char *ts = (const char *)sqlite3_column_text(st, 2);
        if (g_event_count == RS_MAX_EVENTS || !id || !ctx || !ts || strlen(id) >= sizeof(g_events[0].ev.id) ||
            strlen(ctx) >= sizeof(g_events[0].ev.context)) {
            skipped++;
            continue;
        }
        SaveDbEvent *e = &g_events[g_event_count++].ev;
        strcpy(e->id, id);
        strcpy(e->context, ctx);
        e->timestamp = strtoull(ts, NULL, 10);
        e->count = sqlite3_column_int(st, 3);
    }
    int n = g_event_count;
    events_unlock();
    sqlite3_finalize(st);
    rs_log("OrbiSkate: save db: %d play event(s) loaded, %d skipped (too long or table full)", n, skipped);
}

static void flush_play_events(sqlite3 *db) {
    static SaveDbEvent batch[RS_MAX_EVENTS];
    static int index[RS_MAX_EVENTS];
    int n = 0;
    events_lock();
    for (int i = 0; i < g_event_count; i++)
        if (g_events[i].dirty) {
            g_events[i].dirty = 0;
            index[n] = i;
            batch[n++] = g_events[i].ev;
        }
    events_unlock();
    if (!n)
        return;
    sqlite3_stmt *st = NULL;
    int ok = exec(db, "BEGIN IMMEDIATE") &&
             sqlite3_prepare_v2(db,
                                "INSERT INTO play_events VALUES(?1,?2,?3,?4) ON CONFLICT(event_id) DO UPDATE "
                                "SET context=excluded.context,timestamp=excluded.timestamp,event_count=excluded.event_count",
                                -1, &st, NULL) == SQLITE_OK;
    char ts[24];
    for (int i = 0; ok && i < n; i++) {
        snprintf(ts, sizeof(ts), "%llu", (unsigned long long)batch[i].timestamp);
        sqlite3_bind_text(st, 1, batch[i].id, -1, SQLITE_STATIC);
        sqlite3_bind_text(st, 2, batch[i].context, -1, SQLITE_STATIC);
        sqlite3_bind_text(st, 3, ts, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st, 4, batch[i].count);
        ok = sqlite3_step(st) == SQLITE_DONE;
        sqlite3_reset(st);
    }
    sqlite3_finalize(st);
    ok = ok && exec(db, "COMMIT");
    if (!ok) {
        rs_log("OrbiSkate: save db: play events not saved, retrying: %s", sqlite3_errmsg(db));
        exec(db, "ROLLBACK");
        events_lock();
        for (int i = 0; i < n; i++)
            g_events[index[i]].dirty = 1;
        events_unlock();
        return;
    }
    rs_log("OrbiSkate: save db: %d play event(s) saved, first '%s' count %d", n, batch[0].id, (int)batch[0].count);
}

// ---- User values -----------------------------------------------------------------------------
// Same life cycle as play_events (g_events_state, g_events_lock): loaded once, set by the save hook
// (any game thread), written back by the save thread. Scopes: profile_settings_save as ReSkate's
// gameplay settings (bools in 'options'), the other services under their own /settings section.

static const char *const RS_VALUE_SCOPES[SAVE_DB_USER_SERVICES] = {"/settings/gameplay", "/settings/profile_save",
                                                                  "/settings/audio_save"};

#define RS_MAX_USER_VALUES SAVE_DB_MAX_USER_VALUES
static struct {
    SaveDbUserValue v;
    uint8_t dirty;
} g_values[RS_MAX_USER_VALUES];
static int g_value_count;

static const char *value_scope(const SaveDbUserValue *v) {
    return v->service == 0 && v->type == 4 ? "options" : RS_VALUE_SCOPES[v->service];
}

// ReSkate keeps one bool store for the profile options and the gameplay settings: bools of profile_save are kept as
// service 0 ('options'), and given back to both services.
static int user_value_service(const SaveDbUserValue *v) { return v->type == 4 && v->service == 1 ? 0 : v->service; }

static int same_value(const SaveDbUserValue *a, const SaveDbUserValue *b) {
    if (a->type != b->type)
        return 0;
    if (a->type == 1)
        return strcmp(a->text, b->text) == 0;
    if (a->type == 3)
        return a->number == b->number;
    return a->integer == b->integer;
}

int save_db_record_user_value(const SaveDbUserValue *v) {
    if (g_events_state != 1 || v->type < 1 || v->type > 4 || v->service < 0 || v->service >= SAVE_DB_USER_SERVICES ||
        !v->key[0] || !memchr(v->key, 0, sizeof(v->key)) || !memchr(v->text, 0, sizeof(v->text)))
        return 0;
    for (const char *c = v->key; *c; c++)
        if ((unsigned char)*c < 32 || *c == 127)
            return 0; // same rule as ReSkate identifier()
    int kept = 1, service = user_value_service(v);
    events_lock();
    int i = 0;
    while (i < g_value_count && (g_values[i].v.service != service || strcmp(g_values[i].v.key, v->key) != 0))
        i++;
    if (i == RS_MAX_USER_VALUES) {
        kept = 0;
    } else if (i == g_value_count || !same_value(&g_values[i].v, v)) {
        g_values[i].v = *v;
        g_values[i].v.service = service;
        g_values[i].dirty = 1;
        if (i == g_value_count)
            g_value_count++;
    }
    events_unlock();
    if (!kept)
        rs_log("OrbiSkate: save db: user value table full (%d), '%s' not saved", RS_MAX_USER_VALUES, v->key);
    return kept;
}

int save_db_user_values(SaveDbUserValue *out, int max) {
    if (g_events_state == 0)
        return -1;
    events_lock();
    int n = g_value_count < max ? g_value_count : max;
    for (int i = 0; i < n; i++)
        out[i] = g_values[i].v;
    events_unlock();
    return n;
}

static void load_user_values(sqlite3 *db) {
    sqlite3_stmt *st = NULL;
    int skipped = 0;
    if (sqlite3_prepare_v2(db,
                           "SELECT scope,name,json_type(value_json),value_json->>'$' FROM player_settings "
                           "WHERE scope IN ('options','/settings/gameplay','/settings/profile_save','/settings/audio_save')",
                           -1, &st, NULL) != SQLITE_OK) {
        rs_log("OrbiSkate: save db: cannot read player_settings: %s", sqlite3_errmsg(db));
        return;
    }
    events_lock();
    while (sqlite3_step(st) == SQLITE_ROW) {
        const char *scope = (const char *)sqlite3_column_text(st, 0);
        const char *name = (const char *)sqlite3_column_text(st, 1);
        const char *kind = (const char *)sqlite3_column_text(st, 2);
        const char *text = (const char *)sqlite3_column_text(st, 3);
        if (g_value_count == RS_MAX_USER_VALUES || !scope || !name || !kind || strlen(name) >= sizeof(g_values[0].v.key)) {
            skipped++;
            continue;
        }
        SaveDbUserValue *v = &g_values[g_value_count].v;
        memset(v, 0, sizeof(*v));
        v->service = 0; // 'options' and /settings/gameplay
        for (int s = 1; s < SAVE_DB_USER_SERVICES; s++)
            if (strcmp(scope, RS_VALUE_SCOPES[s]) == 0)
                v->service = s;
        if (strcmp(kind, "true") == 0 || strcmp(kind, "false") == 0) {
            v->type = 4;
            v->integer = kind[0] == 't';
        } else if (strcmp(kind, "integer") == 0) {
            v->type = 2;
            v->integer = sqlite3_column_int64(st, 3);
        } else if (strcmp(kind, "real") == 0) {
            v->type = 3;
            v->number = sqlite3_column_double(st, 3);
        } else if (strcmp(kind, "text") == 0 && text && strlen(text) < sizeof(v->text)) {
            v->type = 1;
            strcpy(v->text, text);
        } else {
            skipped++; // null, array, object (ReSkate-only settings) or text too long
            continue;
        }
        strcpy(v->key, name);
        g_value_count++;
    }
    int n = g_value_count;
    events_unlock();
    sqlite3_finalize(st);
    rs_log("OrbiSkate: save db: %d user value(s) loaded, %d skipped", n, skipped);
}

static void flush_user_values(sqlite3 *db) {
    static SaveDbUserValue batch[RS_MAX_USER_VALUES];
    static int index[RS_MAX_USER_VALUES];
    int n = 0;
    events_lock();
    for (int i = 0; i < g_value_count; i++)
        if (g_values[i].dirty) {
            g_values[i].dirty = 0;
            index[n] = i;
            batch[n++] = g_values[i].v;
        }
    events_unlock();
    if (!n)
        return;
    // A key keeps a single row per service: a type change between bool and the rest can move it between
    // 'options' and /settings/gameplay.
    sqlite3_stmt *del = NULL, *ins = NULL;
    int ok = exec(db, "BEGIN IMMEDIATE") &&
             sqlite3_prepare_v2(db, "DELETE FROM player_settings WHERE name=?1 AND (scope=?2 OR scope=?3)", -1, &del,
                                NULL) == SQLITE_OK &&
             sqlite3_prepare_v2(db, "INSERT INTO player_settings VALUES(?4,?1,iif(?3,iif(?2,'true','false'),json_quote(?2)))",
                                -1, &ins, NULL) == SQLITE_OK;
    for (int i = 0; ok && i < n; i++) {
        const SaveDbUserValue *v = &batch[i];
        sqlite3_bind_text(del, 1, v->key, -1, SQLITE_STATIC);
        sqlite3_bind_text(del, 2, RS_VALUE_SCOPES[v->service], -1, SQLITE_STATIC);
        sqlite3_bind_text(del, 3, v->service == 0 ? "options" : RS_VALUE_SCOPES[v->service], -1, SQLITE_STATIC);
        ok = sqlite3_step(del) == SQLITE_DONE;
        sqlite3_reset(del);
        sqlite3_bind_text(ins, 1, v->key, -1, SQLITE_STATIC);
        if (v->type == 1)
            sqlite3_bind_text(ins, 2, v->text, -1, SQLITE_STATIC);
        else if (v->type == 3)
            sqlite3_bind_double(ins, 2, v->number);
        else
            sqlite3_bind_int64(ins, 2, v->integer);
        sqlite3_bind_int(ins, 3, v->type == 4);
        sqlite3_bind_text(ins, 4, value_scope(v), -1, SQLITE_STATIC);
        ok = ok && sqlite3_step(ins) == SQLITE_DONE;
        sqlite3_reset(ins);
    }
    sqlite3_finalize(del);
    sqlite3_finalize(ins);
    ok = ok && exec(db, "COMMIT");
    if (!ok) {
        rs_log("OrbiSkate: save db: user values not saved, retrying: %s", sqlite3_errmsg(db));
        exec(db, "ROLLBACK");
        events_lock();
        for (int i = 0; i < n; i++)
            g_values[index[i]].dirty = 1;
        events_unlock();
        return;
    }
    rs_log("OrbiSkate: save db: %d user value(s) saved, first '%s' (service %d, type %d)", n, batch[0].key,
           (int)batch[0].service, (int)batch[0].type);
}

// ---- Cosmetic loadouts -----------------------------------------------------------------------
// Same life cycle as play_events. The save hook (game thread) hands a blob (save_db.h), the save thread
// writes it as ReSkate's recipes JSON; at load the JSON is turned back into a blob for the load hook.

static struct {
    char id[64];
    uint32_t *blob;
    uint32_t words;
    uint8_t dirty;
} g_loadouts[SAVE_DB_MAX_LOADOUTS];
static int g_loadout_count;

// ReSkate cosmetic_hash: djb2 with xor, 0 for "".
static uint32_t asset_hash(const char *s) {
    if (!*s)
        return 0;
    uint32_t h = 5381;
    for (; *s; s++)
        h = h * 33 ^ (unsigned char)*s;
    return h;
}

static int valid_id(const char *id) {
    size_t n = strlen(id);
    if (!n || n >= sizeof(g_loadouts[0].id))
        return 0;
    for (; *id; id++)
        if ((unsigned char)*id < 32 || *id == 127)
            return 0;
    return 1;
}

int save_db_record_loadout(const char *id, const uint32_t *blob, uint32_t words) {
    if (g_events_state != 1 || !valid_id(id) || !words || words > SAVE_DB_MAX_LOADOUT_WORDS)
        return 0;
    uint32_t *copy = malloc(words * 4u);
    if (!copy)
        return 0;
    memcpy(copy, blob, words * 4u);
    uint32_t *old = NULL;
    int kept = 1;
    events_lock();
    int i = 0;
    while (i < g_loadout_count && strcmp(g_loadouts[i].id, id) != 0)
        i++;
    if (i == SAVE_DB_MAX_LOADOUTS) {
        kept = 0;
        old = copy;
    } else {
        if (i == g_loadout_count) {
            strcpy(g_loadouts[i].id, id);
            g_loadouts[i].blob = NULL;
            g_loadout_count++;
        }
        old = g_loadouts[i].blob;
        g_loadouts[i].blob = copy;
        g_loadouts[i].words = words;
        g_loadouts[i].dirty = 1;
    }
    events_unlock();
    free(old);
    if (!kept)
        rs_log("OrbiSkate: save db: loadout table full (%d), '%s' not saved", SAVE_DB_MAX_LOADOUTS, id);
    return kept;
}

int save_db_loadout(const char *id, uint32_t *out, uint32_t max) {
    if (g_events_state == 0)
        return -1;
    int n = 0;
    events_lock();
    for (int i = 0; i < g_loadout_count; i++)
        if (strcmp(g_loadouts[i].id, id) == 0 && g_loadouts[i].words <= max) {
            memcpy(out, g_loadouts[i].blob, g_loadouts[i].words * 4u);
            n = (int)g_loadouts[i].words;
        }
    events_unlock();
    return n;
}

// Appends to a fixed buffer; *ok drops to 0 on overflow.
static void put(char *buf, size_t cap, size_t *len, int *ok, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = *ok ? vsnprintf(buf + *len, cap - *len, fmt, ap) : 0;
    va_end(ap);
    if (n < 0 || (size_t)n >= cap - *len)
        *ok = 0;
    else
        *len += (size_t)n;
}

static void put_words(char *buf, size_t cap, size_t *len, int *ok, const uint32_t *w, uint32_t n) {
    put(buf, cap, len, ok, "[");
    for (uint32_t i = 0; i < n; i++)
        put(buf, cap, len, ok, i ? ",%u" : "%u", w[i]);
    put(buf, cap, len, ok, "]");
}

// Blob -> ReSkate "recipes" JSON array (malloc'd), NULL if the blob is malformed.
static char *loadout_json(const uint32_t *b, uint32_t n) {
    size_t cap = (size_t)n * 24 + 4096, len = 0;
    char *buf = malloc(cap);
    int ok = buf != NULL;
    uint32_t p = 0;
#define NEED(k) do { if (p + (k) > n) { ok = 0; break; } } while (0)
    NEED(1);
    uint32_t recipes = ok ? b[p++] : 0;
    put(buf, cap, &len, &ok, "[");
    for (uint32_t r = 0; ok && r < recipes; r++) {
        NEED(3);
        if (!ok)
            break;
        uint32_t key = b[p], version = b[p + 1], scalars = b[p + 2];
        p += 3;
        NEED(scalars + 1);
        if (!ok)
            break;
        put(buf, cap, &len, &ok, "%s{\"template_key\":%u,\"template_version\":%u,\"scalar_bits\":", r ? "," : "", key, version);
        put_words(buf, cap, &len, &ok, b + p, scalars);
        p += scalars;
        uint32_t items = b[p++];
        put(buf, cap, &len, &ok, ",\"items\":[");
        for (uint32_t i = 0; ok && i < items; i++) {
            NEED(3);
            if (!ok)
                break;
            uint32_t slot = b[p], asset_words = b[p + 2];
            p += 3;
            NEED(asset_words + 1);
            if (!ok)
                break;
            const char *asset = (const char *)(b + p);
            if (!asset_words || !memchr(asset, 0, asset_words * 4u)) {
                ok = 0;
                break;
            }
            p += asset_words;
            put(buf, cap, &len, &ok, "%s{\"slot\":%u,\"asset\":\"", i ? "," : "", slot);
            for (const char *c = asset; *c; c++)
                put(buf, cap, &len, &ok, *c == '"' || *c == '\\' ? "\\%c" : "%c", *c);
            uint32_t params = b[p++];
            NEED(params);
            if (!ok)
                break;
            put(buf, cap, &len, &ok, "\",\"parameter_bits\":");
            put_words(buf, cap, &len, &ok, b + p, params);
            p += params;
            put(buf, cap, &len, &ok, "}");
        }
        put(buf, cap, &len, &ok, "]}");
    }
#undef NEED
    put(buf, cap, &len, &ok, "]");
    if (!ok || p != n) {
        free(buf);
        return NULL;
    }
    return buf;
}

// Appends the JSON word array `json` to the blob: count, words. 0 if invalid or too long.
static int blob_words(sqlite3_stmt *each, const char *json, uint32_t limit, uint32_t *b, uint32_t *p, uint32_t cap) {
    uint32_t at = *p, count = 0;
    if (!json || at >= cap)
        return 0;
    (*p)++;
    sqlite3_bind_text(each, 1, json, -1, SQLITE_STATIC);
    int ok = 1;
    while (ok && sqlite3_step(each) == SQLITE_ROW) {
        int64_t v = sqlite3_column_int64(each, 0);
        ok = sqlite3_column_type(each, 0) == SQLITE_INTEGER && v >= 0 && v <= 0xffffffffll && count < limit && *p < cap;
        if (ok) {
            b[(*p)++] = (uint32_t)v;
            count++;
        }
    }
    sqlite3_reset(each);
    b[at] = count;
    return ok;
}

// ReSkate "recipes" JSON -> blob (malloc'd), NULL if invalid (same limits as ReSkate decode_loadout).
static uint32_t *loadout_blob(sqlite3 *db, const char *json, uint32_t *words) {
    const uint32_t cap = SAVE_DB_MAX_LOADOUT_WORDS;
    uint32_t *b = malloc(cap * 4u), p = 1, recipes = 0;
    sqlite3_stmt *r = NULL, *items = NULL, *each = NULL;
    int ok = b && sqlite3_prepare_v2(db,
                                     "SELECT value->>'$.template_key',value->>'$.template_version',value->'$.scalar_bits',"
                                     "value->'$.items' FROM json_each(?1)",
                                     -1, &r, NULL) == SQLITE_OK &&
             sqlite3_prepare_v2(db, "SELECT value->>'$.slot',value->>'$.asset',value->'$.parameter_bits' FROM json_each(?1)",
                                -1, &items, NULL) == SQLITE_OK &&
             sqlite3_prepare_v2(db, "SELECT value FROM json_each(?1)", -1, &each, NULL) == SQLITE_OK;
    if (ok)
        sqlite3_bind_text(r, 1, json, -1, SQLITE_STATIC);
    while (ok && sqlite3_step(r) == SQLITE_ROW) {
        ok = ++recipes <= SAVE_DB_MAX_LOADOUT_RECIPES && p + 2 < cap;
        if (!ok)
            break;
        b[p++] = (uint32_t)sqlite3_column_int64(r, 0);
        b[p++] = (uint32_t)sqlite3_column_int64(r, 1);
        ok = blob_words(each, (const char *)sqlite3_column_text(r, 2), 512, b, &p, cap);
        const char *list = (const char *)sqlite3_column_text(r, 3);
        uint32_t count_at = p++, count = 0;
        ok = ok && list && count_at < cap;
        if (ok)
            sqlite3_bind_text(items, 1, list, -1, SQLITE_TRANSIENT);
        while (ok && sqlite3_step(items) == SQLITE_ROW) {
            const char *asset = (const char *)sqlite3_column_text(items, 1);
            uint32_t asset_words = asset ? (uint32_t)(strlen(asset) + 4) / 4 : 0;
            ok = asset && strlen(asset) <= 255 && ++count <= 256 && p + 3 + asset_words < cap;
            if (!ok)
                break;
            b[p++] = (uint32_t)sqlite3_column_int64(items, 0);
            b[p++] = asset_hash(asset);
            b[p++] = asset_words;
            memset(b + p, 0, asset_words * 4u);
            memcpy(b + p, asset, strlen(asset));
            p += asset_words;
            ok = blob_words(each, (const char *)sqlite3_column_text(items, 2), 128, b, &p, cap);
        }
        sqlite3_reset(items);
        if (count_at < cap)
            b[count_at] = count;
    }
    sqlite3_finalize(r);
    sqlite3_finalize(items);
    sqlite3_finalize(each);
    if (!ok || !recipes) {
        free(b);
        return NULL;
    }
    b[0] = recipes;
    *words = p;
    return b;
}

static void load_loadouts(sqlite3 *db) {
    sqlite3_stmt *st = NULL;
    int skipped = 0;
    if (sqlite3_prepare_v2(db, "SELECT preset_id,recipes_json FROM cosmetic_loadouts WHERE recipe_format=1", -1, &st, NULL) !=
        SQLITE_OK) {
        rs_log("OrbiSkate: save db: cannot read cosmetic_loadouts: %s", sqlite3_errmsg(db));
        return;
    }
    while (sqlite3_step(st) == SQLITE_ROW) {
        const char *id = (const char *)sqlite3_column_text(st, 0);
        uint32_t words = 0;
        uint32_t *blob = id && valid_id(id) && g_loadout_count < SAVE_DB_MAX_LOADOUTS
                             ? loadout_blob(db, (const char *)sqlite3_column_text(st, 1), &words)
                             : NULL;
        if (!blob) {
            skipped++;
            continue;
        }
        events_lock();
        strcpy(g_loadouts[g_loadout_count].id, id);
        g_loadouts[g_loadout_count].blob = blob;
        g_loadouts[g_loadout_count].words = words;
        g_loadout_count++;
        events_unlock();
    }
    sqlite3_finalize(st);
    rs_log("OrbiSkate: save db: %d loadout(s) loaded, %d skipped", g_loadout_count, skipped);
}

static void flush_loadouts(sqlite3 *db) {
    for (int i = 0;; i++) {
        char id[sizeof(g_loadouts[0].id)];
        uint32_t *blob = NULL, words = 0;
        events_lock();
        if (i >= g_loadout_count) {
            events_unlock();
            return;
        }
        if (g_loadouts[i].dirty) {
            g_loadouts[i].dirty = 0;
            strcpy(id, g_loadouts[i].id);
            words = g_loadouts[i].words;
            blob = malloc(words * 4u);
            if (blob)
                memcpy(blob, g_loadouts[i].blob, words * 4u);
            else
                g_loadouts[i].dirty = 1;
        }
        events_unlock();
        if (!blob)
            continue;
        char *json = loadout_json(blob, words);
        free(blob);
        if (!json) {
            rs_log("OrbiSkate: save db: loadout '%s' malformed, not saved", id);
            continue;
        }
        sqlite3_stmt *st = NULL;
        int ok = sqlite3_prepare_v2(db,
                                    "INSERT INTO cosmetic_loadouts VALUES(?1,1,?2,'{}') ON CONFLICT(preset_id) DO UPDATE "
                                    "SET recipe_format=1,recipes_json=excluded.recipes_json",
                                    -1, &st, NULL) == SQLITE_OK;
        if (ok) {
            sqlite3_bind_text(st, 1, id, -1, SQLITE_STATIC);
            sqlite3_bind_text(st, 2, json, -1, SQLITE_STATIC);
            ok = sqlite3_step(st) == SQLITE_DONE;
        }
        sqlite3_finalize(st);
        free(json);
        if (!ok) {
            rs_log("OrbiSkate: save db: loadout '%s' not saved, retrying: %s", id, sqlite3_errmsg(db));
            events_lock();
            g_loadouts[i].dirty = 1;
            events_unlock();
            return;
        }
        rs_log("OrbiSkate: save db: loadout '%s' saved (%u words)", id, words);
    }
}

// ---- Challenge progress ----------------------------------------------------------------------
// ReSkate Store::begin_challenge / finish_challenge. One malloc'd record per challenge ever begun.

typedef struct {
    char id[64];
    uint32_t attempt, receipt_attempt;
    int goal_count, receipt_count;
    char goals[SAVE_DB_MAX_CHALLENGE_GOALS][64];   // completed criteria, all attempts (challenge_goals)
    char receipt[SAVE_DB_MAX_CHALLENGE_GOALS][64]; // criteria of the receipt (challenge_receipts.goals_json)
    uint8_t dirty;
} ChallengeProgress;
static ChallengeProgress *g_progress[SAVE_DB_MAX_CHALLENGE_PROGRESS];
static int g_progress_count;

static ChallengeProgress *find_progress(const char *id, int create) {
    for (int i = 0; i < g_progress_count; i++)
        if (strcmp(g_progress[i]->id, id) == 0)
            return g_progress[i];
    if (!create || g_progress_count == SAVE_DB_MAX_CHALLENGE_PROGRESS)
        return NULL;
    ChallengeProgress *p = calloc(1, sizeof(*p));
    if (p) {
        strcpy(p->id, id);
        g_progress[g_progress_count++] = p;
    }
    return p;
}

static int add_goal(char list[][64], int *count, const char *goal) {
    for (int i = 0; i < *count; i++)
        if (strcmp(list[i], goal) == 0)
            return 1;
    if (*count == SAVE_DB_MAX_CHALLENGE_GOALS || strlen(goal) >= 64)
        return 0;
    strcpy(list[(*count)++], goal);
    return 1;
}

uint32_t save_db_challenge_begin(const char *id) {
    if (g_events_state != 1 || !valid_id(id))
        return 0;
    events_lock();
    ChallengeProgress *p = find_progress(id, 1);
    uint32_t attempt = p && p->attempt < 0xfffffffeu ? ++p->attempt : 0;
    if (attempt)
        p->dirty = 1;
    events_unlock();
    return attempt;
}

int save_db_challenge_end(const char *id, uint32_t attempt, const char *const *goals, int count) {
    if (g_events_state != 1 || !valid_id(id) || count < 0 || count > SAVE_DB_MAX_CHALLENGE_GOALS)
        return 0;
    char submitted[SAVE_DB_MAX_CHALLENGE_GOALS][64];
    int n = 0, ok = 1;
    for (int i = 0; ok && i < count; i++)
        ok = valid_id(goals[i]) && add_goal(submitted, &n, goals[i]);
    events_lock();
    ChallengeProgress *p = ok ? find_progress(id, 0) : NULL;
    ok = p && attempt && p->attempt == attempt;
    if (ok && p->receipt_attempt == attempt) { // same completion delivered again: must not conflict
        ok = p->receipt_count == n;
        for (int i = 0; ok && i < n; i++) {
            int found = 0;
            for (int j = 0; j < p->receipt_count; j++)
                found |= strcmp(p->receipt[j], submitted[i]) == 0;
            ok = found;
        }
    } else if (ok) {
        for (int i = 0; ok && i < n; i++)
            ok = add_goal(p->goals, &p->goal_count, submitted[i]);
        memcpy(p->receipt, submitted, sizeof(submitted));
        p->receipt_count = n;
        p->receipt_attempt = attempt;
        p->dirty = 1;
    }
    events_unlock();
    return ok;
}

static void load_challenge_progress(sqlite3 *db) {
    sqlite3_stmt *st = NULL;
    int ok = sqlite3_prepare_v2(db,
                                "SELECT p.challenge_id,p.attempt,'g',g.goal_id FROM challenge_progress p "
                                "LEFT JOIN challenge_goals g USING(challenge_id) "
                                "UNION ALL SELECT r.challenge_id,r.attempt,'r',j.value FROM challenge_receipts r, "
                                "json_each(r.goals_json) j",
                                -1, &st, NULL) == SQLITE_OK;
    if (!ok) {
        rs_log("OrbiSkate: save db: cannot read challenge progress: %s", sqlite3_errmsg(db));
        return;
    }
    events_lock();
    while (sqlite3_step(st) == SQLITE_ROW) {
        const char *id = (const char *)sqlite3_column_text(st, 0);
        const char *kind = (const char *)sqlite3_column_text(st, 2);
        const char *goal = (const char *)sqlite3_column_text(st, 3);
        ChallengeProgress *p = id && valid_id(id) ? find_progress(id, 1) : NULL;
        if (!p)
            continue;
        uint32_t attempt = (uint32_t)sqlite3_column_int64(st, 1);
        if (kind[0] == 'g') {
            p->attempt = attempt;
            if (goal)
                add_goal(p->goals, &p->goal_count, goal);
        } else {
            p->receipt_attempt = attempt;
            if (goal)
                add_goal(p->receipt, &p->receipt_count, goal);
        }
    }
    int n = g_progress_count;
    events_unlock();
    sqlite3_finalize(st);
    rs_log("OrbiSkate: save db: %d challenge progress record(s) loaded", n);
}

static char *goals_json(char list[][64], int n) {
    char *buf = malloc(64 * 2 * SAVE_DB_MAX_CHALLENGE_GOALS + 64);
    size_t len = 0, cap = 64 * 2 * SAVE_DB_MAX_CHALLENGE_GOALS + 64;
    int ok = buf != NULL;
    put(buf, cap, &len, &ok, "[");
    for (int i = 0; i < n; i++) {
        put(buf, cap, &len, &ok, i ? ",\"" : "\"");
        for (const char *c = list[i]; *c; c++)
            put(buf, cap, &len, &ok, *c == '"' || *c == '\\' ? "\\%c" : "%c", *c);
        put(buf, cap, &len, &ok, "\"");
    }
    put(buf, cap, &len, &ok, "]");
    if (!ok) {
        free(buf);
        return NULL;
    }
    return buf;
}

static void flush_challenge_progress(sqlite3 *db) {
    static ChallengeProgress copy;
    for (int i = 0;; i++) {
        events_lock();
        if (i >= g_progress_count) {
            events_unlock();
            return;
        }
        int dirty = g_progress[i]->dirty;
        if (dirty) {
            copy = *g_progress[i];
            g_progress[i]->dirty = 0;
        }
        events_unlock();
        if (!dirty)
            continue;
        char *receipt = copy.receipt_attempt ? goals_json(copy.receipt, copy.receipt_count) : NULL;
        sqlite3_stmt *st = NULL;
        char attempt[16], receipt_attempt[16];
        snprintf(attempt, sizeof(attempt), "%u", copy.attempt);
        snprintf(receipt_attempt, sizeof(receipt_attempt), "%u", copy.receipt_attempt);
        int ok = exec(db, "BEGIN IMMEDIATE") &&
                 sqlite3_prepare_v2(db,
                                    "INSERT INTO challenge_progress VALUES(?1,?2,'{}') ON CONFLICT(challenge_id) DO UPDATE "
                                    "SET attempt=excluded.attempt",
                                    -1, &st, NULL) == SQLITE_OK;
        if (ok) {
            sqlite3_bind_text(st, 1, copy.id, -1, SQLITE_STATIC);
            sqlite3_bind_int64(st, 2, copy.attempt);
            ok = sqlite3_step(st) == SQLITE_DONE;
        }
        sqlite3_finalize(st);
        st = NULL;
        ok = ok && sqlite3_prepare_v2(db, "DELETE FROM challenge_goals WHERE challenge_id=?1", -1, &st, NULL) == SQLITE_OK;
        if (ok) {
            sqlite3_bind_text(st, 1, copy.id, -1, SQLITE_STATIC);
            ok = sqlite3_step(st) == SQLITE_DONE;
        }
        sqlite3_finalize(st);
        st = NULL;
        ok = ok && sqlite3_prepare_v2(db, "INSERT INTO challenge_goals VALUES(?1,?2,?3)", -1, &st, NULL) == SQLITE_OK;
        for (int g = 0; ok && g < copy.goal_count; g++) {
            sqlite3_bind_text(st, 1, copy.id, -1, SQLITE_STATIC);
            sqlite3_bind_text(st, 2, copy.goals[g], -1, SQLITE_STATIC);
            sqlite3_bind_int(st, 3, g);
            ok = sqlite3_step(st) == SQLITE_DONE;
            sqlite3_reset(st);
        }
        sqlite3_finalize(st);
        st = NULL;
        if (ok && copy.receipt_attempt) {
            ok = receipt && sqlite3_prepare_v2(db,
                                               "INSERT INTO challenge_receipts VALUES(?1,?2,'committed',?3,'[]','{}') "
                                               "ON CONFLICT(challenge_id) DO UPDATE SET attempt=excluded.attempt,"
                                               "goals_json=excluded.goals_json",
                                               -1, &st, NULL) == SQLITE_OK;
            if (ok) {
                sqlite3_bind_text(st, 1, copy.id, -1, SQLITE_STATIC);
                sqlite3_bind_int64(st, 2, copy.receipt_attempt);
                sqlite3_bind_text(st, 3, receipt, -1, SQLITE_STATIC);
                ok = sqlite3_step(st) == SQLITE_DONE;
            }
            sqlite3_finalize(st);
        }
        free(receipt);
        ok = ok && exec(db, "COMMIT");
        if (!ok) {
            rs_log("OrbiSkate: save db: challenge '%s' not saved, retrying: %s", copy.id, sqlite3_errmsg(db));
            exec(db, "ROLLBACK");
            events_lock();
            g_progress[i]->dirty = 1;
            events_unlock();
            return;
        }
        rs_log("OrbiSkate: save db: challenge '%s' saved (attempt %s, %d goal(s), receipt attempt %s)", copy.id, attempt,
               copy.goal_count, receipt_attempt);
    }
}

// ---- Quests ----------------------------------------------------------------------------------

static struct {
    char id[64];
    int state;
    uint8_t dirty;
} g_quests[SAVE_DB_MAX_QUESTS];
static int g_quest_count;

int save_db_ready(void) { return g_events_state == 1; }

int save_db_quest(const char *id) {
    int state = -1;
    if (g_events_state != 1)
        return -1;
    events_lock();
    for (int i = 0; i < g_quest_count; i++)
        if (strcmp(g_quests[i].id, id) == 0)
            state = g_quests[i].state;
    events_unlock();
    return state;
}

int save_db_set_quest(const char *id, int state) {
    if (g_events_state != 1 || !valid_id(id) || state < 0 || state > 6)
        return 0;
    int i = 0, kept = 1;
    events_lock();
    while (i < g_quest_count && strcmp(g_quests[i].id, id) != 0)
        i++;
    if (i == SAVE_DB_MAX_QUESTS) {
        kept = 0;
    } else if (i == g_quest_count || g_quests[i].state != state) {
        if (i == g_quest_count)
            strcpy(g_quests[g_quest_count++].id, id);
        g_quests[i].state = state;
        g_quests[i].dirty = 1;
    }
    events_unlock();
    return kept;
}

static void load_quests(sqlite3 *db) {
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "SELECT quest_id,state FROM quests", -1, &st, NULL) != SQLITE_OK) {
        rs_log("OrbiSkate: save db: cannot read quests: %s", sqlite3_errmsg(db));
        return;
    }
    events_lock();
    while (sqlite3_step(st) == SQLITE_ROW && g_quest_count < SAVE_DB_MAX_QUESTS) {
        const char *id = (const char *)sqlite3_column_text(st, 0);
        if (!id || !valid_id(id))
            continue;
        strcpy(g_quests[g_quest_count].id, id);
        g_quests[g_quest_count++].state = sqlite3_column_int(st, 1);
    }
    int n = g_quest_count;
    events_unlock();
    sqlite3_finalize(st);
    rs_log("OrbiSkate: save db: %d quest state(s) loaded", n);
}

static void flush_quests(sqlite3 *db) {
    for (int i = 0;; i++) {
        char id[64];
        int state = 0, dirty = 0;
        events_lock();
        if (i >= g_quest_count) {
            events_unlock();
            return;
        }
        if ((dirty = g_quests[i].dirty)) {
            g_quests[i].dirty = 0;
            strcpy(id, g_quests[i].id);
            state = g_quests[i].state;
        }
        events_unlock();
        if (!dirty)
            continue;
        sqlite3_stmt *st = NULL;
        int ok = sqlite3_prepare_v2(db, "INSERT INTO quests VALUES(?1,?2) ON CONFLICT(quest_id) DO UPDATE SET state=excluded.state",
                                    -1, &st, NULL) == SQLITE_OK;
        if (ok) {
            sqlite3_bind_text(st, 1, id, -1, SQLITE_STATIC);
            sqlite3_bind_int(st, 2, state);
            ok = sqlite3_step(st) == SQLITE_DONE;
        }
        sqlite3_finalize(st);
        if (!ok) {
            rs_log("OrbiSkate: save db: quest '%s' not saved, retrying: %s", id, sqlite3_errmsg(db));
            events_lock();
            g_quests[i].dirty = 1;
            events_unlock();
            return;
        }
        rs_log("OrbiSkate: save db: quest '%s' saved (state %d)", id, state);
    }
}

// ---- Challenge catalog -----------------------------------------------------------------------
// RS_CHALLENGES_PATH parsed with SQLite's JSON functions, so the save thread (the only SQLite user)
// loads it. Strings are allocated once and never freed: the game keeps reading them.

static const SaveDbChallenge *g_challenges;
static volatile int g_challenge_count = -1;

int save_db_challenges(const SaveDbChallenge **out) {
    int n = g_challenge_count;
    __sync_synchronize(); // g_challenges is complete before the count is published
    *out = g_challenges;
    return n;
}

static char *read_file(const char *path) {
    int32_t fd = sceKernelOpen(path, RS_O_RDONLY, 0);
    if (fd < 0)
        return NULL;
    off_t size = sceKernelLseek(fd, 0, RS_SEEK_END);
    char *text = size > 0 && size < (64 << 20) ? malloc((size_t)size + 1) : NULL;
    if (text && (int64_t)sceKernelPread(fd, text, (size_t)size, 0) == size) {
        text[size] = 0;
    } else {
        free(text);
        text = NULL;
    }
    sceKernelClose(fd);
    return text;
}

static const char *dup_column(sqlite3_stmt *st, int i) {
    const char *s = (const char *)sqlite3_column_text(st, i);
    return strdup(s ? s : "");
}

// One row per goal, ordered by challenge: challenges without goals are left out, as ReSkate's add_challenge.
static int load_challenges(sqlite3 *db) {
    static const char *const types[] = {"OTS", "Slam", "Line", "Session", "Stunt", "OTL", "Speedline"};
    char *json = read_file(RS_CHALLENGES_PATH);
    if (!json) {
        rs_log("OrbiSkate: challenges: cannot read %s, no local challenges", RS_CHALLENGES_PATH);
        return 0;
    }
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db,
                           "SELECT c.key,json_extract(c.value,'$.type'),json_extract(c.value,'$.neighborhood'),"
                           "json_extract(c.value,'$.title_key'),json_extract(c.value,'$.description_key'),"
                           "json_extract(c.value,'$.available'),json_extract(g.value,'$.id'),json_extract(g.value,'$.title_key'),"
                           "json_extract(g.value,'$.feed_key'),json_extract(g.value,'$.short_description_key'),"
                           "json_extract(g.value,'$.description_key'),json_extract(g.value,'$.optional') "
                           "FROM json_each(?1) c, json_each(c.value,'$.goals') g ORDER BY c.key, g.key",
                           -1, &st, NULL) != SQLITE_OK) {
        rs_log("OrbiSkate: challenges: %s", sqlite3_errmsg(db));
        free(json);
        return 0;
    }
    sqlite3_bind_text(st, 1, json, -1, SQLITE_STATIC);
    int rows = 0, rc;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW)
        rows++;
    SaveDbChallenge *list = rc == SQLITE_DONE ? calloc((size_t)rows + 1, sizeof(*list)) : NULL;
    SaveDbGoal *goals = list ? calloc((size_t)rows + 1, sizeof(*goals)) : NULL;
    int n = 0, g = 0, skipped = 0;
    sqlite3_reset(st);
    while (goals && sqlite3_step(st) == SQLITE_ROW) {
        const char *id = (const char *)sqlite3_column_text(st, 0), *type = (const char *)sqlite3_column_text(st, 1);
        if (!id || !type || !sqlite3_column_text(st, 6))
            continue;
        if (!n || strcmp(list[n - 1].id, id) != 0) {
            size_t t = 0;
            while (t < sizeof(types) / sizeof(types[0]) && strcmp(types[t], type) != 0)
                t++;
            if (t == sizeof(types) / sizeof(types[0])) { // no DingoChallengeType_ for it (counted once per goal row)
                skipped++;
                continue;
            }
            list[n++] = (SaveDbChallenge){dup_column(st, 0), types[t], dup_column(st, 2), dup_column(st, 3),
                                          dup_column(st, 4), (int)t + 1, sqlite3_column_int(st, 5), 0, &goals[g]};
        }
        list[n - 1].goal_count++;
        goals[g++] = (SaveDbGoal){dup_column(st, 6), dup_column(st, 7), dup_column(st, 8),
                                  dup_column(st, 9), dup_column(st, 10), sqlite3_column_int(st, 11)};
    }
    sqlite3_finalize(st);
    free(json);
    if (!goals) {
        rs_log("OrbiSkate: challenges: %s is not a valid catalog: %s", RS_CHALLENGES_PATH, sqlite3_errmsg(db));
        free(list);
        return 0;
    }
    g_challenges = list;
    rs_log("OrbiSkate: challenges: %d loaded from %s (%d goal rows, %d goal rows of an unknown type skipped)", n,
           RS_CHALLENGES_PATH, rows, skipped);
    return n;
}

static void *save_thread(void *arg) {
    int challenges = 0;
    if (arg) { // the catalog does not depend on the save
        sqlite3 *mem = open_db(":memory:", SQLITE_OPEN_READWRITE);
        challenges = mem ? load_challenges(mem) : 0;
        sqlite3_close(mem);
    }
    __sync_synchronize();
    g_challenge_count = challenges;
    sceKernelMkdir(RS_SAVE_DIR, 0777);
    int32_t fd = sceKernelOpen(RS_SAVE_DB_PATH, RS_O_RDONLY, 0);
    if (fd >= 0) {
        sceKernelClose(fd);
        rs_log("OrbiSkate: save db: reopening %s (SQLite %s)", RS_SAVE_DB_PATH, sqlite3_libversion());
    } else {
        rs_log("OrbiSkate: save db: creating %s (SQLite %s)", RS_SAVE_DB_PATH, sqlite3_libversion());
        if (!create_db()) {
            g_events_state = -1;
            return NULL;
        }
    }
    sqlite3 *db = verify_db() ? open_db(RS_SAVE_DB_PATH, SQLITE_OPEN_READWRITE) : NULL;
    if (!db || !exec(db, "PRAGMA foreign_keys=ON; PRAGMA journal_mode=DELETE; PRAGMA synchronous=EXTRA;")) {
        g_events_state = -1; // hydrate with nothing, record nothing
        return NULL;
    }
    seed_defaults(db);
    load_play_events(db);
    load_user_values(db);
    load_loadouts(db);
    load_challenge_progress(db);
    load_quests(db);
    g_events_state = 1;
    for (;;) {
        sceKernelUsleep(1000000);
        flush_play_events(db);
        flush_user_values(db);
        flush_loadouts(db);
        flush_challenge_progress(db);
        flush_quests(db);
    }
}

int save_db_start(int load_catalog) {
    OrbisPthread th;
    OrbisPthreadAttr attr;
    scePthreadAttrInit(&attr);
    scePthreadAttrSetstacksize(&attr, RS_SAVE_STACK_SIZE);
    if (scePthreadCreate(&th, &attr, save_thread, (void *)(intptr_t)load_catalog, "rs_save") != 0) {
        g_events_state = -1;
        g_challenge_count = 0;
        return 0;
    }
    scePthreadDetach(th);
    return 1;
}
