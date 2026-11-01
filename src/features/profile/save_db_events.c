// SPDX-License-Identifier: GPL-3.0-or-later

#include "features/profile/save_db_internal.h"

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
static volatile uint32_t g_events_revision;


// count < 0: one more send; else the saved count becomes `count`, or stays if at_least and already higher
// (ReSkate Store::set_bus_stop_state).
static void update_play_event(const char *id, int count, int at_least) {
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
        if (count >= 0) {
            if (!at_least || g_events[i].ev.count < count)
                g_events[i].ev.count = count;
        } else if (g_events[i].ev.count < 2147483647)
            g_events[i].ev.count++;
        g_events[i].dirty = 1;
        g_events_revision++;
    }
    events_unlock();
    if (full)
        rs_log("OrbiSkate: save db: event table full (%d), play event '%s' not saved", RS_MAX_EVENTS, id);
}

void save_db_record_play_event(const char *id) { update_play_event(id, -1, 0); }
void save_db_set_play_event_count(const char *id, int count, int at_least) {
    update_play_event(id, count < 0 ? 0 : count, at_least);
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

void load_play_events(sqlite3 *db) {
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

void flush_play_events(sqlite3 *db) {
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
    int ok = sdb_exec(db, "BEGIN IMMEDIATE") &&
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
    ok = ok && sdb_exec(db, "COMMIT");
    if (!ok) {
        rs_log("OrbiSkate: save db: play events not saved, retrying: %s", sqlite3_errmsg(db));
        sdb_exec(db, "ROLLBACK");
        events_lock();
        for (int i = 0; i < n; i++)
            g_events[index[i]].dirty = 1;
        events_unlock();
        return;
    }
    rs_log("OrbiSkate: save db: %d play event(s) saved, first '%s' count %d", n, batch[0].id, (int)batch[0].count);
}
