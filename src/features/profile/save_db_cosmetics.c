// SPDX-License-Identifier: GPL-3.0-or-later

#include "features/profile/save_db_internal.h"

// ---- Cosmetic catalog ------------------------------------------------------------------------
// RS_COSMETICS_PATH (pc/catalog/cosmetics.py, ReSkate content_cache::Catalogs items and reserved()) parsed with
// SQLite's JSON functions by the save thread, sorted by key. Strings are allocated once and never freed.

static const SaveDbCosmetic *g_cosmetics;
static volatile int g_cosmetic_count = -1;

int save_db_cosmetics(const SaveDbCosmetic **out) {
    int n = g_cosmetic_count;
    __sync_synchronize(); // g_cosmetics is complete before the count is published
    *out = g_cosmetics;
    return n;
}

static const char *dup_or_null(sqlite3_stmt *st, int i) {
    const char *s = (const char *)sqlite3_column_text(st, i);
    return s ? strdup(s) : NULL;
}

void load_cosmetics(sqlite3 *db) {
    char *json = sdb_read_file(RS_COSMETICS_PATH);
    sqlite3_stmt *st = NULL;
    int n = 0, rows = 0, rc = SQLITE_ERROR;
    SaveDbCosmetic *list = NULL;
    if (json && sqlite3_prepare_v2(db,
                                   "SELECT i.key,json_extract(i.value,'$.title'),json_extract(i.value,'$.description'),"
                                   "json_extract(i.value,'$.rarity_id'),json_extract(i.value,'$.group'),"
                                   "json_extract(i.value,'$.browser_category'),json_extract(i.value,'$.object_type'),"
                                   "i.key IN (SELECT value FROM json_each(?1,'$.reserved')) "
                                   "FROM json_each(?1,'$.items') i ORDER BY i.key",
                                   -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, json, -1, SQLITE_STATIC);
        while ((rc = sqlite3_step(st)) == SQLITE_ROW)
            rows++;
        list = rc == SQLITE_DONE ? calloc((size_t)rows + 1, sizeof(*list)) : NULL;
        sqlite3_reset(st);
        while (list && n < rows && sqlite3_step(st) == SQLITE_ROW)
            list[n++] = (SaveDbCosmetic){dup_or_null(st, 0), dup_or_null(st, 1), dup_or_null(st, 2), dup_or_null(st, 3),
                                         dup_or_null(st, 4), dup_or_null(st, 5), dup_or_null(st, 6),
                                         sqlite3_column_int(st, 7)};
    }
    sqlite3_finalize(st);
    int had_json = json != NULL;
    free(json);
    g_cosmetics = list;
    __sync_synchronize();
    g_cosmetic_count = list ? n : 0;
    if (list)
        rs_log("OrbiSkate: cosmetics: %d catalog item(s) loaded from %s", n, RS_COSMETICS_PATH);
    else
        rs_log("OrbiSkate: cosmetics: no readable %s (%s), nothing owned", RS_COSMETICS_PATH,
               had_json ? sqlite3_errmsg(db) : "missing");
}
