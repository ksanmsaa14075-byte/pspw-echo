// SPDX-License-Identifier: GPL-3.0-or-later

#include "features/profile/save_db_internal.h"

// ---- Quests ----------------------------------------------------------------------------------

static struct {
    char id[64];
    int state;
    uint8_t dirty;
} g_quests[SAVE_DB_MAX_QUESTS];
static int g_quest_count;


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

void load_quests(sqlite3 *db) {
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

void flush_quests(sqlite3 *db) {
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
