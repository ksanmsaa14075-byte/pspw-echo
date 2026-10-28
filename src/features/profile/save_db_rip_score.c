// SPDX-License-Identifier: GPL-3.0-or-later

#include "features/profile/save_db_internal.h"

// ---- RIP score (table rip_score, ReSkate Store::saved_rip_score). Loaded once; the debug menu edits it (save_db_set_rip_score). ----

static SaveDbRipScore g_rip_score;
static int g_rip_score_loaded;
static int g_rip_score_dirty;

int save_db_rip_score(SaveDbRipScore *out) {
    if (g_events_state != 1)
        return -1;
    events_lock();
    int ok = g_rip_score_loaded;
    *out = g_rip_score;
    events_unlock();
    return ok;
}

int save_db_set_rip_score(int64_t score, int64_t cap, int32_t level) {
    // Same bounds as the table CHECKs, so a flush can never be refused.
    if (g_events_state != 1 || score < 0 || cap < 1 || cap > 1000000000 || score > cap || level < 1 || level > 10000)
        return 0;
    events_lock();
    g_rip_score.score = score;
    g_rip_score.cap = cap;
    g_rip_score.level = level;
    g_rip_score_loaded = 1;
    g_rip_score_dirty = 1;
    events_unlock();
    return 1;
}

void flush_rip_score(sqlite3 *db) {
    SaveDbRipScore v;
    events_lock();
    int dirty = g_rip_score_dirty;
    g_rip_score_dirty = 0;
    v = g_rip_score;
    events_unlock();
    if (!dirty)
        return;
    sqlite3_stmt *st = NULL;
    int ok = sqlite3_prepare_v2(db, "INSERT INTO rip_score VALUES(1,?1,?2,?3,'{}') ON CONFLICT(id) DO UPDATE SET "
                                    "score=excluded.score,cap=excluded.cap,level=excluded.level",
                                -1, &st, NULL) == SQLITE_OK;
    if (ok) {
        sqlite3_bind_int64(st, 1, v.score);
        sqlite3_bind_int64(st, 2, v.cap);
        sqlite3_bind_int(st, 3, v.level);
        ok = sqlite3_step(st) == SQLITE_DONE;
    }
    sqlite3_finalize(st);
    if (!ok) {
        rs_log("OrbiSkate: save db: rip score not saved, retrying: %s", sqlite3_errmsg(db));
        events_lock();
        g_rip_score_dirty = 1;
        events_unlock();
        return;
    }
    rs_log("OrbiSkate: save db: rip score saved %lld/%lld level %d", (long long)v.score, (long long)v.cap, v.level);
}

void load_rip_score(sqlite3 *db) {
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "SELECT score,cap,level FROM rip_score WHERE id=1", -1, &st, NULL) != SQLITE_OK) {
        rs_log("OrbiSkate: save db: cannot read rip_score: %s", sqlite3_errmsg(db));
        return;
    }
    if (sqlite3_step(st) == SQLITE_ROW) {
        events_lock();
        g_rip_score.score = sqlite3_column_int64(st, 0);
        g_rip_score.cap = sqlite3_column_int64(st, 1);
        g_rip_score.level = sqlite3_column_int(st, 2);
        g_rip_score_loaded = 1;
        events_unlock();
        rs_log("OrbiSkate: save db: rip score %lld/%lld level %d", (long long)g_rip_score.score,
               (long long)g_rip_score.cap, g_rip_score.level);
    }
    sqlite3_finalize(st);
}
