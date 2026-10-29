// SPDX-License-Identifier: GPL-3.0-or-later

#include "features/profile/save_db_internal.h"

// ---- Native profile options ------------------------------------------------------------------
// ReSkate Store::native_profile_option: the two cloud option groups of DingoProfileSettingsManager (locations 1, 2) and the applied gameplay settings (location 3,
// features/profile/gameplay_settings.c), saved as
// player_settings('/settings/native_profile_options/<location>', key). Same life cycle as the user values.

#define RS_NATIVE_SCOPE "/settings/native_profile_options/"
static struct {
    SaveDbNativeOption o;
    uint8_t dirty;
} g_native[SAVE_DB_MAX_NATIVE_OPTIONS];
static int g_native_count;

static int find_native(int location, const char *key) {
    for (int i = 0; i < g_native_count; i++)
        if (g_native[i].o.location == location && strcmp(g_native[i].o.key, key) == 0)
            return i;
    return -1;
}

int save_db_record_native_option(const SaveDbNativeOption *o) {
    if (g_events_state != 1 || (o->location < 0 || o->location > 3) || o->kind < 1 || o->kind > 3 || !o->key[0] ||
        !memchr(o->key, 0, sizeof(o->key)))
        return 0;
    for (const char *c = o->key; *c; c++)
        if ((unsigned char)*c < 32 || *c == 127)
            return 0;
    int kept = 1;
    events_lock();
    int i = find_native(o->location, o->key);
    if (i < 0 && g_native_count == SAVE_DB_MAX_NATIVE_OPTIONS) {
        kept = 0;
    } else if (i < 0 || g_native[i].o.kind != o->kind || g_native[i].o.value != o->value) {
        if (i < 0)
            i = g_native_count++;
        g_native[i].o = *o;
        g_native[i].dirty = 1;
    }
    events_unlock();
    if (!kept)
        rs_log("OrbiSkate: save db: native option table full (%d), '%s' not saved", SAVE_DB_MAX_NATIVE_OPTIONS, o->key);
    return kept;
}

int save_db_native_option(int location, const char *key, SaveDbNativeOption *out) {
    if (g_events_state != 1)
        return g_events_state == 0 ? -1 : 0;
    events_lock();
    int i = find_native(location, key);
    if (i >= 0)
        *out = g_native[i].o;
    events_unlock();
    return i >= 0;
}

int save_db_native_list(int location, SaveDbNativeOption *out, int max) {
    if (g_events_state != 1)
        return g_events_state == 0 ? -1 : 0;
    int n = 0;
    events_lock();
    for (int i = 0; i < g_native_count && n < max; i++)
        if (g_native[i].o.location == location)
            out[n++] = g_native[i].o;
    events_unlock();
    return n;
}

void load_native_options(sqlite3 *db) {
    sqlite3_stmt *st = NULL;
    int skipped = 0;
    if (sqlite3_prepare_v2(db,
                           "SELECT substr(scope,34),name,json_type(value_json),value_json->>'$' FROM player_settings "
                           "WHERE scope IN ('" RS_NATIVE_SCOPE "0','" RS_NATIVE_SCOPE "1','" RS_NATIVE_SCOPE "2','" RS_NATIVE_SCOPE "3')",
                           -1, &st, NULL) != SQLITE_OK) {
        rs_log("OrbiSkate: save db: cannot read native options: %s", sqlite3_errmsg(db));
        return;
    }
    events_lock();
    while (sqlite3_step(st) == SQLITE_ROW) {
        const char *location = (const char *)sqlite3_column_text(st, 0);
        const char *name = (const char *)sqlite3_column_text(st, 1);
        const char *kind = (const char *)sqlite3_column_text(st, 2);
        if (g_native_count == SAVE_DB_MAX_NATIVE_OPTIONS || !location || !name || !kind ||
            strlen(name) >= sizeof(g_native[0].o.key)) {
            skipped++;
            continue;
        }
        SaveDbNativeOption *o = &g_native[g_native_count].o;
        memset(o, 0, sizeof(*o));
        o->location = location[0] - '0';
        if (strcmp(kind, "true") == 0 || strcmp(kind, "false") == 0) {
            o->kind = 1;
            o->value = kind[0] == 't';
        } else if (strcmp(kind, "integer") == 0) {
            o->kind = 2;
            o->value = (double)sqlite3_column_int64(st, 3);
        } else if (strcmp(kind, "real") == 0) {
            o->kind = 3;
            o->value = sqlite3_column_double(st, 3);
        } else {
            skipped++; // text (CString options are not saved on the console yet) or other JSON
            continue;
        }
        strcpy(o->key, name);
        g_native_count++;
    }
    int n = g_native_count;
    events_unlock();
    sqlite3_finalize(st);
    rs_log("OrbiSkate: save db: %d native option(s) loaded, %d skipped", n, skipped);
}

void flush_native_options(sqlite3 *db) {
    static SaveDbNativeOption batch[SAVE_DB_MAX_NATIVE_OPTIONS];
    static int index[SAVE_DB_MAX_NATIVE_OPTIONS];
    int n = 0;
    events_lock();
    for (int i = 0; i < g_native_count; i++)
        if (g_native[i].dirty) {
            g_native[i].dirty = 0;
            index[n] = i;
            batch[n++] = g_native[i].o;
        }
    events_unlock();
    if (!n)
        return;
    sqlite3_stmt *ins = NULL;
    int ok = sdb_exec(db, "BEGIN IMMEDIATE") &&
             sqlite3_prepare_v2(db,
                                "INSERT OR REPLACE INTO player_settings VALUES('" RS_NATIVE_SCOPE "'||?1,?2,"
                                "CASE ?3 WHEN 1 THEN iif(?4,'true','false') WHEN 2 THEN json_quote(cast(?4 AS INTEGER)) "
                                "ELSE json_quote(?4) END)",
                                -1, &ins, NULL) == SQLITE_OK;
    for (int i = 0; ok && i < n; i++) {
        sqlite3_bind_int(ins, 1, batch[i].location);
        sqlite3_bind_text(ins, 2, batch[i].key, -1, SQLITE_STATIC);
        sqlite3_bind_int(ins, 3, batch[i].kind);
        sqlite3_bind_double(ins, 4, batch[i].value);
        ok = sqlite3_step(ins) == SQLITE_DONE;
        sqlite3_reset(ins);
    }
    sqlite3_finalize(ins);
    ok = ok && sdb_exec(db, "COMMIT");
    if (!ok) {
        rs_log("OrbiSkate: save db: native options not saved, retrying: %s", sqlite3_errmsg(db));
        sdb_exec(db, "ROLLBACK");
        events_lock();
        for (int i = 0; i < n; i++)
            g_native[index[i]].dirty = 1;
        events_unlock();
        return;
    }
    rs_log("OrbiSkate: save db: %d native option(s) saved, first '%s' (location %d)", n, batch[0].key,
           (int)batch[0].location);
}
