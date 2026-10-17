// SPDX-License-Identifier: GPL-3.0-or-later

#include "features/profile/save_db_internal.h"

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

void load_user_values(sqlite3 *db) {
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

void flush_user_values(sqlite3 *db) {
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
    int ok = sdb_exec(db, "BEGIN IMMEDIATE") &&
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
    ok = ok && sdb_exec(db, "COMMIT");
    if (!ok) {
        rs_log("OrbiSkate: save db: user values not saved, retrying: %s", sqlite3_errmsg(db));
        sdb_exec(db, "ROLLBACK");
        events_lock();
        for (int i = 0; i < n; i++)
            g_values[index[i]].dirty = 1;
        events_unlock();
        return;
    }
    rs_log("OrbiSkate: save db: %d user value(s) saved, first '%s' (service %d, type %d)", n, batch[0].key,
           (int)batch[0].service, (int)batch[0].type);
}
