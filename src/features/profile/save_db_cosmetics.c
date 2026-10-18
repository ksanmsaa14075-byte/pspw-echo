// SPDX-License-Identifier: GPL-3.0-or-later

#include "features/profile/save_db_internal.h"

// ---- Cosmetic catalog ------------------------------------------------------------------------
// RS_COSMETICS_PATH (pc/catalog/cosmetics.py, ReSkate content_cache::Catalogs items and reserved()) parsed with
// SQLite's JSON functions by the save thread, sorted by key. Strings are allocated once and never freed.

static const SaveDbCosmetic *g_cosmetics;
static volatile int g_cosmetic_count = -1;
static const SaveDbObjectCategory *g_categories;
static int g_category_count;

int save_db_object_categories(const SaveDbObjectCategory **out) {
    int n = g_cosmetic_count < 0 ? -1 : g_category_count;
    __sync_synchronize();
    *out = g_categories;
    return n;
}

static const char *dup_or_null(sqlite3_stmt *st, int i) {
    const char *s = (const char *)sqlite3_column_text(st, i);
    return s ? strdup(s) : NULL;
}

// One row per group (categories without groups are kept with one row of NULL group), in record order.
static void load_object_categories(sqlite3 *db, const char *json) {
    sqlite3_stmt *st = NULL;
    int rows = 0, rc = SQLITE_ERROR, n = 0, g = 0;
    if (sqlite3_prepare_v2(db,
                           "SELECT c.key,json_extract(c.value,'$.id'),json_extract(c.value,'$.title'),"
                           "json_extract(c.value,'$.priority'),json_extract(c.value,'$.quick_drop'),"
                           "json_extract(gr.value,'$.id'),json_extract(gr.value,'$.title'),json_extract(gr.value,'$.priority') "
                           "FROM json_each(?1,'$.object_categories') c LEFT JOIN json_each(c.value,'$.groups') gr "
                           "ORDER BY c.key,gr.key",
                           -1, &st, NULL) != SQLITE_OK)
        return;
    sqlite3_bind_text(st, 1, json, -1, SQLITE_STATIC);
    while ((rc = sqlite3_step(st)) == SQLITE_ROW)
        rows++;
    SaveDbObjectCategory *cats = rc == SQLITE_DONE ? calloc((size_t)rows + 1, sizeof(*cats)) : NULL;
    SaveDbObjectGroup *groups = cats ? calloc((size_t)rows + 1, sizeof(*groups)) : NULL;
    sqlite3_reset(st);
    int last_key = -1;
    while (groups && sqlite3_step(st) == SQLITE_ROW) {
        if (!sqlite3_column_text(st, 1))
            continue;
        int key = sqlite3_column_int(st, 0); // record index of the category
        if (key != last_key) {
            last_key = key;
            cats[n++] = (SaveDbObjectCategory){dup_or_null(st, 1), dup_or_null(st, 2),
                                               (uint32_t)sqlite3_column_int(st, 3), sqlite3_column_int(st, 4), 0, NULL};
        }
        if (sqlite3_column_text(st, 5)) {
            groups[g++] = (SaveDbObjectGroup){dup_or_null(st, 5), dup_or_null(st, 6), (uint32_t)sqlite3_column_int(st, 7)};
            cats[n - 1].group_count++;
        }
    }
    sqlite3_finalize(st);
    for (int i = 0, at = 0; groups && i < n; i++) {
        cats[i].groups = &groups[at];
        at += cats[i].group_count;
    }
    g_categories = groups ? cats : NULL;
    g_category_count = groups ? n : 0;
}

int save_db_cosmetics(const SaveDbCosmetic **out) {
    int n = g_cosmetic_count;
    __sync_synchronize(); // g_cosmetics is complete before the count is published
    *out = g_cosmetics;
    return n;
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
    if (list)
        load_object_categories(db, json);
    int had_json = json != NULL;
    free(json);
    g_cosmetics = list;
    __sync_synchronize();
    g_cosmetic_count = list ? n : 0;
    if (list)
        rs_log("OrbiSkate: cosmetics: %d catalog item(s), %d object categories loaded from %s", n, g_category_count,
               RS_COSMETICS_PATH);
    else
        rs_log("OrbiSkate: cosmetics: no readable %s (%s), nothing owned", RS_COSMETICS_PATH,
               had_json ? sqlite3_errmsg(db) : "missing");
}
