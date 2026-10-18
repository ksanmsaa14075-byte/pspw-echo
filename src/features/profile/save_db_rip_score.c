// SPDX-License-Identifier: GPL-3.0-or-later

#include "features/profile/save_db_internal.h"

// ---- RIP score (table rip_score, ReSkate Store::saved_rip_score). Read once; nothing writes it on the console. ----

static SaveDbRipScore g_rip_score;
static int g_rip_score_loaded;

int save_db_rip_score(SaveDbRipScore *out) {
    if (g_events_state != 1)
        return -1;
    events_lock();
    int ok = g_rip_score_loaded;
    *out = g_rip_score;
    events_unlock();
    return ok;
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
