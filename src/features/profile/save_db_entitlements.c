// SPDX-License-Identifier: GPL-3.0-or-later

#include "features/profile/save_db_internal.h"

// ---- Entitlements (table entitlements, ReSkate Store::entitlement / set_bus_stop_state). In memory, thread-safe. ----

static struct {
    char id[64];
    uint8_t owned, dirty;
} g_entitlements[SAVE_DB_MAX_ENTITLEMENTS];
static int g_entitlement_count;

int save_db_entitlement(const char *id) {
    int owned = -1;
    if (g_events_state != 1)
        return -1;
    events_lock();
    for (int i = 0; i < g_entitlement_count; i++)
        if (strcmp(g_entitlements[i].id, id) == 0)
            owned = g_entitlements[i].owned;
    events_unlock();
    return owned;
}

int save_db_set_entitlement(const char *id, int owned) {
    if (g_events_state != 1 || !valid_id(id) || strlen(id) >= sizeof(g_entitlements[0].id))
        return 0;
    int i = 0, kept = 1;
    events_lock();
    while (i < g_entitlement_count && strcmp(g_entitlements[i].id, id) != 0)
        i++;
    if (i == SAVE_DB_MAX_ENTITLEMENTS) {
        kept = 0;
    } else if (i == g_entitlement_count || g_entitlements[i].owned != (owned != 0)) {
        if (i == g_entitlement_count)
            strcpy(g_entitlements[g_entitlement_count++].id, id);
        g_entitlements[i].owned = owned != 0;
        g_entitlements[i].dirty = 1;
    }
    events_unlock();
    return kept;
}

void load_entitlements(sqlite3 *db) {
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "SELECT entitlement_id,owned FROM entitlements", -1, &st, NULL) != SQLITE_OK) {
        rs_log("OrbiSkate: save db: cannot read entitlements: %s", sqlite3_errmsg(db));
        return;
    }
    events_lock();
    while (sqlite3_step(st) == SQLITE_ROW && g_entitlement_count < SAVE_DB_MAX_ENTITLEMENTS) {
        const char *id = (const char *)sqlite3_column_text(st, 0);
        if (!id || !valid_id(id) || strlen(id) >= sizeof(g_entitlements[0].id))
            continue;
        strcpy(g_entitlements[g_entitlement_count].id, id);
        g_entitlements[g_entitlement_count++].owned = sqlite3_column_int(st, 1) != 0;
    }
    int n = g_entitlement_count;
    events_unlock();
    sqlite3_finalize(st);
    rs_log("OrbiSkate: save db: %d entitlement(s) loaded", n);
}

void flush_entitlements(sqlite3 *db) {
    for (int i = 0;; i++) {
        char id[64];
        int owned = 0, dirty = 0;
        events_lock();
        if (i >= g_entitlement_count) {
            events_unlock();
            return;
        }
        if ((dirty = g_entitlements[i].dirty)) {
            g_entitlements[i].dirty = 0;
            strcpy(id, g_entitlements[i].id);
            owned = g_entitlements[i].owned;
        }
        events_unlock();
        if (!dirty)
            continue;
        sqlite3_stmt *st = NULL;
        int ok = sqlite3_prepare_v2(db, "INSERT INTO entitlements VALUES(?1,?2) ON CONFLICT(entitlement_id) DO UPDATE "
                                        "SET owned=excluded.owned", -1, &st, NULL) == SQLITE_OK;
        if (ok) {
            sqlite3_bind_text(st, 1, id, -1, SQLITE_STATIC);
            sqlite3_bind_int(st, 2, owned);
            ok = sqlite3_step(st) == SQLITE_DONE;
        }
        sqlite3_finalize(st);
        if (!ok) {
            rs_log("OrbiSkate: save db: entitlement '%s' not saved, retrying: %s", id, sqlite3_errmsg(db));
            events_lock();
            g_entitlements[i].dirty = 1;
            events_unlock();
            return;
        }
        rs_log("OrbiSkate: save db: entitlement '%s' saved (owned %d)", id, owned);
    }
}
