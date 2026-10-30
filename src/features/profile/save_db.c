// SPDX-License-Identifier: GPL-3.0-or-later
//
// Local save database. SQLite is built from reference/ReSkate/External/sqlite/sqlite3.c with
// SQLITE_OS_OTHER: this file supplies the OS layer (a VFS over sceKernel* file calls) and the
// database setup, ported from ReSkate's Engine/Core/Storage/save_database.cpp.
//
// SQLite is built single-threaded (SQLITE_THREADSAFE=0): only the save thread may call it.


#include "features/profile/save_db_internal.h"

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

int sdb_exec(sqlite3 *db, const char *sql) {
    char *err = NULL;
    int rc = sqlite3_exec(db, sql, NULL, NULL, &err);
    if (rc != SQLITE_OK)
        rs_log("OrbiSkate: save db: %s (%.60s)", err ? err : sqlite3_errstr(rc), sql);
    sqlite3_free(err);
    return rc == SQLITE_OK;
}

// Runs a one-row, one-column query. Returns its integer (or 1 if text equals `text`), -1 on error.
int64_t sdb_query(sqlite3 *db, const char *sql, const char *text) {
    sqlite3_stmt *st = NULL;
    int64_t v = -1;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW)
        v = text ? strcmp((const char *)sqlite3_column_text(st, 0) ?: "", text) == 0 : sqlite3_column_int64(st, 0);
    else
        rs_log("OrbiSkate: save db: %s (%s)", sqlite3_errmsg(db), sql);
    sqlite3_finalize(st);
    return v;
}

// Called every RS_SQLITE_SLICE virtual machine steps: a short sleep lets every other thread run, whatever its priority,
// so a long catalog parse never holds a core (or a lock a starved game thread waits for).
#define RS_SQLITE_SLICE 20000
static int sqlite_pause(void *arg) {
    sceKernelUsleep(50);
    return 0; // continue
}

sqlite3 *open_db(const char *path, int flags) {
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(path, &db, flags, NULL) != SQLITE_OK) {
        rs_log("OrbiSkate: save db: cannot open %s: %s", path, db ? sqlite3_errmsg(db) : "out of memory");
        sqlite3_close(db);
        return NULL;
    }
    sqlite3_extended_result_codes(db, 1);
    sqlite3_progress_handler(db, RS_SQLITE_SLICE, sqlite_pause, NULL);
    return db;
}

// Builds an empty database of `kind` next to `path` (at `tmp`), then renames it, as ReSkate's initialize().
// A crash leaves only `tmp`, which the next attempt deletes. `seed` (may be NULL) runs in the same transaction.
int sdb_create(const char *path, const char *tmp, const char *kind, const char *const *tables, int count,
               const char *seed) {
    char journal[96], meta[96];
    snprintf(journal, sizeof(journal), "%s-journal", tmp);
    snprintf(meta, sizeof(meta), "INSERT INTO metadata VALUES('kind','%s');", kind);
    sceKernelUnlink(tmp);
    sceKernelUnlink(journal);
    sqlite3 *db = open_db(tmp, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
    if (!db)
        return 0;
    int ok = sdb_exec(db, "PRAGMA foreign_keys=ON; PRAGMA journal_mode=DELETE; PRAGMA synchronous=EXTRA;"
                      "BEGIN IMMEDIATE; PRAGMA application_id=1381190484; PRAGMA user_version=1;"
                      "CREATE TABLE metadata(key TEXT PRIMARY KEY NOT NULL,value TEXT NOT NULL) STRICT, WITHOUT ROWID;") &&
             sdb_exec(db, meta);
    for (int i = 0; ok && i < count; i++)
        ok = sdb_exec(db, tables[i]);
    ok = ok && (!seed || sdb_exec(db, seed)) && sdb_exec(db, "COMMIT");
    sqlite3_close(db);
    if (ok && sceKernelRename(tmp, path) < 0) {
        rs_log("OrbiSkate: save db: cannot rename %s", tmp);
        ok = 0;
    }
    return ok;
}

// Same checks as ReSkate's verify(), plus the table count (`count` tables and metadata).
int sdb_verify(const char *path, const char *kind, int count) {
    sqlite3 *db = open_db(path, SQLITE_OPEN_READWRITE);
    if (!db)
        return 0;
    int64_t app = sdb_query(db, "PRAGMA application_id", NULL);
    int64_t ver = sdb_query(db, "PRAGMA user_version", NULL);
    int64_t is_kind = sdb_query(db, "SELECT value FROM metadata WHERE key='kind'", kind);
    int64_t check = sdb_query(db, "PRAGMA quick_check(1)", "ok");
    int64_t tables = sdb_query(db, "SELECT count(*) FROM sqlite_schema WHERE type='table'", NULL);
    sqlite3_close(db);
    int ok = app == RS_APPLICATION_ID && ver == 1 && is_kind == 1 && check == 1 && tables == count + 1;
    rs_log("OrbiSkate: save db: %s %s application_id=0x%lx user_version=%ld kind=%ld quick_check=%ld tables=%ld", path,
           ok ? "OK" : "INVALID, left untouched", (long)app, (long)ver, (long)is_kind, (long)check, (long)tables);
    return ok;
}

// ReSkate seed_completed_onboarding: the defaults are merged once per defaults version, missing rows only (explicit
// values and resets are kept). Gives a new profile ReSkate's start: onboarding done, intro quests claimed, unlocks.
static void seed_defaults(sqlite3 *db) {
    int64_t version = sdb_query(db, "SELECT coalesce((SELECT defaults_version FROM profile_meta),0)", NULL);
    if (version < 0 || version >= RS_DEFAULTS_VERSION)
        return;
    int ok = sdb_exec(db, "BEGIN IMMEDIATE") && sdb_exec(db, RS_DEFAULTS_SQL) && sdb_exec(db, "COMMIT");
    if (!ok)
        sdb_exec(db, "ROLLBACK");
    rs_log("OrbiSkate: save db: defaults version %ld -> %d %s", (long)version, RS_DEFAULTS_VERSION,
           ok ? "merged" : "NOT merged");
}


// ---- Shared state ----------------------------------------------------------------------------
// One lock and one load state for every table: loaded once by the save thread, changed by the game
// hooks (any thread), written back by the save thread.
volatile int g_events_lock;
volatile int g_events_state; // 0 loading, 1 loaded, -1 no database

// Game hooks take it too: after a short spin, sleep, so a game thread never spins on a core where the holder (the save
// thread, between SQLite steps) cannot run.
void events_lock(void) {
    for (unsigned spins = 0; __sync_lock_test_and_set(&g_events_lock, 1); spins++)
        if (spins >= 64)
            sceKernelUsleep(10);
}

void events_unlock(void) { __sync_lock_release(&g_events_lock); }

int save_db_ready(void) { return g_events_state == 1; }

// Ids and keys: non-empty, shorter than 64 bytes, no control character (ReSkate identifier()).
int valid_id(const char *id) {
    size_t n = strlen(id);
    if (!n || n >= 64) // every id buffer is char[64]
        return 0;
    for (; *id; id++)
        if ((unsigned char)*id < 32 || *id == 127)
            return 0;
    return 1;
}


// Appends to a fixed buffer; *ok drops to 0 on overflow.
void sdb_put(char *buf, size_t cap, size_t *len, int *ok, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = *ok ? vsnprintf(buf + *len, cap - *len, fmt, ap) : 0;
    va_end(ap);
    if (n < 0 || (size_t)n >= cap - *len)
        *ok = 0;
    else
        *len += (size_t)n;
}

void sdb_put_words(char *buf, size_t cap, size_t *len, int *ok, const uint32_t *w, uint32_t n) {
    sdb_put(buf, cap, len, ok, "[");
    for (uint32_t i = 0; i < n; i++)
        sdb_put(buf, cap, len, ok, i ? ",%u" : "%u", w[i]);
    sdb_put(buf, cap, len, ok, "]");
}


// Whole file, NUL-terminated (malloc'd, caller frees), NULL if missing, empty or 64 MiB or more.
char *sdb_read_file(const char *path) {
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

extern volatile uint64_t g_client; // runtime/client_tick.c, set by the first client tick
#define RS_NETWORK_DELAY_US (15u * 1000000u)

static int file_exists(const char *path) {
    int32_t fd = sceKernelOpen(path, RS_O_RDONLY, 0);
    if (fd >= 0)
        sceKernelClose(fd);
    return fd >= 0;
}

// Catalogs present on the console are loaded at once; the network waits for the game (see download_catalogs).
static void load_catalogs(int flags, int *missing) {
    sqlite3 *mem = open_db(":memory:", SQLITE_OPEN_READWRITE);
    if ((flags & SAVE_DB_LOAD_CHALLENGES) && !(*missing & SAVE_DB_LOAD_CHALLENGES)) {
        int n = mem ? load_challenges(mem) : 0;
        __sync_synchronize();
        g_challenge_count = n;
    }
    if ((flags & SAVE_DB_LOAD_COSMETICS) && !(*missing & SAVE_DB_LOAD_COSMETICS) && mem)
        load_cosmetics(mem);
    sqlite3_close(mem);
}

// The plugin's own HTTP/SSL use while the game initializes its network froze the game at boot (since the 1.29
// challenges.json download): downloads now start 15 s after the first client tick. A catalog already on the console is
// replaced for the next start; a missing one is loaded as soon as it is downloaded.
static void download_catalogs(int flags, int missing) {
    if (flags & SAVE_DB_LOAD_CHALLENGES)
        rs_download(RS_ASSETS_URL "/challenges.json", RS_CHALLENGES_PATH);
    if (flags & SAVE_DB_LOAD_COSMETICS)
        rs_download(RS_ASSETS_URL "/cosmetics.json", RS_COSMETICS_PATH);
    if (missing) {
        int none = 0;
        load_catalogs(missing, &none);
    }
}

static void *save_thread(void *arg) {
    int flags = (int)(intptr_t)arg, missing = 0;
    // Nothing (file, SQLite, log) until the game runs: every freeze on the boot loading screen (about one start in two,
    // with or without aio_fix_505) stopped the whole process while this thread parsed the catalogs during the game's
    // own early boot. The game ticks well before it needs the save (play events readiness comes much later).
    for (int waited = 0; !g_client && waited < 600; waited++) // 60 s at most (no client_tick hook: never set)
        sceKernelUsleep(100000);
    sceKernelMkdir(RS_SAVE_DIR, 0777);
    if ((flags & SAVE_DB_LOAD_CHALLENGES) && !file_exists(RS_CHALLENGES_PATH))
        missing |= SAVE_DB_LOAD_CHALLENGES;
    if ((flags & SAVE_DB_LOAD_COSMETICS) && !file_exists(RS_COSMETICS_PATH))
        missing |= SAVE_DB_LOAD_COSMETICS;
    load_catalogs(flags, &missing);
    if (!(flags & SAVE_DB_LOAD_CHALLENGES) || (missing & SAVE_DB_LOAD_CHALLENGES))
        g_challenge_count = 0; // nothing until a download brings one
    sceKernelMkdir(RS_SAVE_DIR, 0777);
    int32_t fd = sceKernelOpen(RS_SAVE_DB_PATH, RS_O_RDONLY, 0);
    if (fd >= 0) {
        sceKernelClose(fd);
        rs_log("OrbiSkate: save db: reopening %s (SQLite %s)", RS_SAVE_DB_PATH, sqlite3_libversion());
    } else {
        rs_log("OrbiSkate: save db: creating %s (SQLite %s)", RS_SAVE_DB_PATH, sqlite3_libversion());
        if (!sdb_create(RS_SAVE_DB_PATH, RS_SAVE_TMP, "profile", RS_PROFILE_TABLES, RS_PROFILE_TABLE_COUNT, NULL)) {
            g_events_state = -1;
            return NULL;
        }
    }
    sqlite3 *db = sdb_verify(RS_SAVE_DB_PATH, "profile", RS_PROFILE_TABLE_COUNT) ? open_db(RS_SAVE_DB_PATH, SQLITE_OPEN_READWRITE) : NULL;
    if (!db || !sdb_exec(db, "PRAGMA foreign_keys=ON; PRAGMA journal_mode=DELETE; PRAGMA synchronous=EXTRA;")) {
        g_events_state = -1; // hydrate with nothing, record nothing
        return NULL;
    }
    seed_defaults(db);
    load_play_events(db);
    load_user_values(db);
    load_loadouts(db);
    load_challenge_progress(db);
    load_quests(db);
    load_rip_score(db);
    load_selected_preset(db);
    load_entitlements(db);
    load_native_options(db);
    sqlite3 *objects_db = open_placements();
    g_events_state = 1;
    uint64_t game_since = 0;
    for (;;) {
        sceKernelUsleep(1000000);
        if (flags && g_client) {
            uint64_t now = sceKernelGetProcessTime();
            if (!game_since)
                game_since = now;
            else if (now - game_since >= RS_NETWORK_DELAY_US) {
                download_catalogs(flags, missing);
                flags = 0;
            }
        }
        flush_play_events(db);
        flush_user_values(db);
        flush_loadouts(db);
        flush_challenge_progress(db);
        flush_quests(db);
        flush_rip_score(db);
        flush_selected_preset(db);
        flush_entitlements(db);
        flush_native_options(db);
        flush_placements(objects_db);
    }
}

int save_db_start(int flags) {
    if (!rs_thread_start(save_thread, (void *)(intptr_t)flags, RS_SAVE_STACK_SIZE, "rs_save")) {
        g_events_state = -1;
        g_challenge_count = 0;
        return 0;
    }
    return 1;
}
