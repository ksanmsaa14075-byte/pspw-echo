// SPDX-License-Identifier: GPL-3.0-or-later

#include "features/profile/save_db_internal.h"

// ---- Cosmetic loadouts -----------------------------------------------------------------------
// Same life cycle as play_events. The save hook (game thread) hands a blob (save_db.h), the save thread
// writes it as ReSkate's recipes JSON; at load the JSON is turned back into a blob for the load hook.

static struct {
    char id[64];
    uint32_t *blob;
    uint32_t words;
    uint8_t dirty;
} g_loadouts[SAVE_DB_MAX_LOADOUTS];
static int g_loadout_count;

// ReSkate cosmetic_hash: djb2 with xor, 0 for "".
static uint32_t asset_hash(const char *s) {
    if (!*s)
        return 0;
    uint32_t h = 5381;
    for (; *s; s++)
        h = h * 33 ^ (unsigned char)*s;
    return h;
}

int save_db_record_loadout(const char *id, const uint32_t *blob, uint32_t words) {
    if (g_events_state != 1 || !valid_id(id) || !words || words > SAVE_DB_MAX_LOADOUT_WORDS)
        return 0;
    uint32_t *copy = malloc(words * 4u);
    if (!copy)
        return 0;
    memcpy(copy, blob, words * 4u);
    uint32_t *old = NULL;
    int kept = 1;
    events_lock();
    int i = 0;
    while (i < g_loadout_count && strcmp(g_loadouts[i].id, id) != 0)
        i++;
    if (i == SAVE_DB_MAX_LOADOUTS) {
        kept = 0;
        old = copy;
    } else {
        if (i == g_loadout_count) {
            strcpy(g_loadouts[i].id, id);
            g_loadouts[i].blob = NULL;
            g_loadout_count++;
        }
        old = g_loadouts[i].blob;
        g_loadouts[i].blob = copy;
        g_loadouts[i].words = words;
        g_loadouts[i].dirty = 1;
    }
    events_unlock();
    free(old);
    if (!kept)
        rs_log("OrbiSkate: save db: loadout table full (%d), '%s' not saved", SAVE_DB_MAX_LOADOUTS, id);
    return kept;
}

int save_db_loadout(const char *id, uint32_t *out, uint32_t max) {
    if (g_events_state == 0)
        return -1;
    int n = 0;
    events_lock();
    for (int i = 0; i < g_loadout_count; i++)
        if (strcmp(g_loadouts[i].id, id) == 0 && g_loadouts[i].words <= max) {
            memcpy(out, g_loadouts[i].blob, g_loadouts[i].words * 4u);
            n = (int)g_loadouts[i].words;
        }
    events_unlock();
    return n;
}

// Blob -> ReSkate "recipes" JSON array (malloc'd), NULL if the blob is malformed.
static char *loadout_json(const uint32_t *b, uint32_t n) {
    size_t cap = (size_t)n * 24 + 4096, len = 0;
    char *buf = malloc(cap);
    int ok = buf != NULL;
    uint32_t p = 0;
#define NEED(k) do { if (p + (k) > n) { ok = 0; break; } } while (0)
    NEED(1);
    uint32_t recipes = ok ? b[p++] : 0;
    sdb_put(buf, cap, &len, &ok, "[");
    for (uint32_t r = 0; ok && r < recipes; r++) {
        NEED(3);
        if (!ok)
            break;
        uint32_t key = b[p], version = b[p + 1], scalars = b[p + 2];
        p += 3;
        NEED(scalars + 1);
        if (!ok)
            break;
        sdb_put(buf, cap, &len, &ok, "%s{\"template_key\":%u,\"template_version\":%u,\"scalar_bits\":", r ? "," : "", key, version);
        sdb_put_words(buf, cap, &len, &ok, b + p, scalars);
        p += scalars;
        uint32_t items = b[p++];
        sdb_put(buf, cap, &len, &ok, ",\"items\":[");
        for (uint32_t i = 0; ok && i < items; i++) {
            NEED(3);
            if (!ok)
                break;
            uint32_t slot = b[p], asset_words = b[p + 2];
            p += 3;
            NEED(asset_words + 1);
            if (!ok)
                break;
            const char *asset = (const char *)(b + p);
            if (!asset_words || !memchr(asset, 0, asset_words * 4u)) {
                ok = 0;
                break;
            }
            p += asset_words;
            sdb_put(buf, cap, &len, &ok, "%s{\"slot\":%u,\"asset\":\"", i ? "," : "", slot);
            for (const char *c = asset; *c; c++)
                sdb_put(buf, cap, &len, &ok, *c == '"' || *c == '\\' ? "\\%c" : "%c", *c);
            uint32_t params = b[p++];
            NEED(params);
            if (!ok)
                break;
            sdb_put(buf, cap, &len, &ok, "\",\"parameter_bits\":");
            sdb_put_words(buf, cap, &len, &ok, b + p, params);
            p += params;
            sdb_put(buf, cap, &len, &ok, "}");
        }
        sdb_put(buf, cap, &len, &ok, "]}");
    }
#undef NEED
    sdb_put(buf, cap, &len, &ok, "]");
    if (!ok || p != n) {
        free(buf);
        return NULL;
    }
    return buf;
}

// Appends the JSON word array `json` to the blob: count, words. 0 if invalid or too long.
static int blob_words(sqlite3_stmt *each, const char *json, uint32_t limit, uint32_t *b, uint32_t *p, uint32_t cap) {
    uint32_t at = *p, count = 0;
    if (!json || at >= cap)
        return 0;
    (*p)++;
    sqlite3_bind_text(each, 1, json, -1, SQLITE_STATIC);
    int ok = 1;
    while (ok && sqlite3_step(each) == SQLITE_ROW) {
        int64_t v = sqlite3_column_int64(each, 0);
        ok = sqlite3_column_type(each, 0) == SQLITE_INTEGER && v >= 0 && v <= 0xffffffffll && count < limit && *p < cap;
        if (ok) {
            b[(*p)++] = (uint32_t)v;
            count++;
        }
    }
    sqlite3_reset(each);
    b[at] = count;
    return ok;
}

// ReSkate "recipes" JSON -> blob (malloc'd), NULL if invalid (same limits as ReSkate decode_loadout).
static uint32_t *loadout_blob(sqlite3 *db, const char *json, uint32_t *words) {
    const uint32_t cap = SAVE_DB_MAX_LOADOUT_WORDS;
    uint32_t *b = malloc(cap * 4u), p = 1, recipes = 0;
    sqlite3_stmt *r = NULL, *items = NULL, *each = NULL;
    int ok = b && sqlite3_prepare_v2(db,
                                     "SELECT value->>'$.template_key',value->>'$.template_version',value->'$.scalar_bits',"
                                     "value->'$.items' FROM json_each(?1)",
                                     -1, &r, NULL) == SQLITE_OK &&
             sqlite3_prepare_v2(db, "SELECT value->>'$.slot',value->>'$.asset',value->'$.parameter_bits' FROM json_each(?1)",
                                -1, &items, NULL) == SQLITE_OK &&
             sqlite3_prepare_v2(db, "SELECT value FROM json_each(?1)", -1, &each, NULL) == SQLITE_OK;
    if (ok)
        sqlite3_bind_text(r, 1, json, -1, SQLITE_STATIC);
    while (ok && sqlite3_step(r) == SQLITE_ROW) {
        ok = ++recipes <= SAVE_DB_MAX_LOADOUT_RECIPES && p + 2 < cap;
        if (!ok)
            break;
        b[p++] = (uint32_t)sqlite3_column_int64(r, 0);
        b[p++] = (uint32_t)sqlite3_column_int64(r, 1);
        ok = blob_words(each, (const char *)sqlite3_column_text(r, 2), 512, b, &p, cap);
        const char *list = (const char *)sqlite3_column_text(r, 3);
        uint32_t count_at = p++, count = 0;
        ok = ok && list && count_at < cap;
        if (ok)
            sqlite3_bind_text(items, 1, list, -1, SQLITE_TRANSIENT);
        while (ok && sqlite3_step(items) == SQLITE_ROW) {
            const char *asset = (const char *)sqlite3_column_text(items, 1);
            uint32_t asset_words = asset ? (uint32_t)(strlen(asset) + 4) / 4 : 0;
            ok = asset && strlen(asset) <= 255 && ++count <= 256 && p + 3 + asset_words < cap;
            if (!ok)
                break;
            b[p++] = (uint32_t)sqlite3_column_int64(items, 0);
            b[p++] = asset_hash(asset);
            b[p++] = asset_words;
            memset(b + p, 0, asset_words * 4u);
            memcpy(b + p, asset, strlen(asset));
            p += asset_words;
            ok = blob_words(each, (const char *)sqlite3_column_text(items, 2), 128, b, &p, cap);
        }
        sqlite3_reset(items);
        if (count_at < cap)
            b[count_at] = count;
    }
    sqlite3_finalize(r);
    sqlite3_finalize(items);
    sqlite3_finalize(each);
    if (!ok || !recipes) {
        free(b);
        return NULL;
    }
    b[0] = recipes;
    *words = p;
    return b;
}

void load_loadouts(sqlite3 *db) {
    sqlite3_stmt *st = NULL;
    int skipped = 0;
    if (sqlite3_prepare_v2(db, "SELECT preset_id,recipes_json FROM cosmetic_loadouts WHERE recipe_format=1", -1, &st, NULL) !=
        SQLITE_OK) {
        rs_log("OrbiSkate: save db: cannot read cosmetic_loadouts: %s", sqlite3_errmsg(db));
        return;
    }
    while (sqlite3_step(st) == SQLITE_ROW) {
        const char *id = (const char *)sqlite3_column_text(st, 0);
        uint32_t words = 0;
        uint32_t *blob = id && valid_id(id) && g_loadout_count < SAVE_DB_MAX_LOADOUTS
                             ? loadout_blob(db, (const char *)sqlite3_column_text(st, 1), &words)
                             : NULL;
        if (!blob) {
            skipped++;
            continue;
        }
        events_lock();
        strcpy(g_loadouts[g_loadout_count].id, id);
        g_loadouts[g_loadout_count].blob = blob;
        g_loadouts[g_loadout_count].words = words;
        g_loadout_count++;
        events_unlock();
    }
    sqlite3_finalize(st);
    st = NULL;
    if (sqlite3_prepare_v2(db, "SELECT recipes_json FROM player_card WHERE id=1 AND recipe_format=1", -1, &st, NULL) ==
            SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW) {
        uint32_t words = 0;
        uint32_t *blob = g_loadout_count < SAVE_DB_MAX_LOADOUTS
                             ? loadout_blob(db, (const char *)sqlite3_column_text(st, 0), &words)
                             : NULL;
        if (blob) {
            events_lock();
            strcpy(g_loadouts[g_loadout_count].id, SAVE_DB_PLAYER_CARD_ID);
            g_loadouts[g_loadout_count].blob = blob;
            g_loadouts[g_loadout_count].words = words;
            g_loadout_count++;
            events_unlock();
        } else {
            skipped++;
        }
    }
    sqlite3_finalize(st);
    rs_log("OrbiSkate: save db: %d loadout(s) loaded (RIP Card included), %d skipped", g_loadout_count, skipped);
}

void flush_loadouts(sqlite3 *db) {
    for (int i = 0;; i++) {
        char id[sizeof(g_loadouts[0].id)];
        uint32_t *blob = NULL, words = 0;
        events_lock();
        if (i >= g_loadout_count) {
            events_unlock();
            return;
        }
        if (g_loadouts[i].dirty) {
            g_loadouts[i].dirty = 0;
            strcpy(id, g_loadouts[i].id);
            words = g_loadouts[i].words;
            blob = malloc(words * 4u);
            if (blob)
                memcpy(blob, g_loadouts[i].blob, words * 4u);
            else
                g_loadouts[i].dirty = 1;
        }
        events_unlock();
        if (!blob)
            continue;
        char *json = loadout_json(blob, words);
        free(blob);
        if (!json) {
            rs_log("OrbiSkate: save db: loadout '%s' malformed, not saved", id);
            continue;
        }
        sqlite3_stmt *st = NULL;
        int card = strcmp(id, SAVE_DB_PLAYER_CARD_ID) == 0;
        int ok = sqlite3_prepare_v2(db,
                                    card ? "INSERT INTO player_card VALUES(1,1,?2,'{}') ON CONFLICT(id) DO UPDATE "
                                           "SET recipe_format=1,recipes_json=excluded.recipes_json"
                                         : "INSERT INTO cosmetic_loadouts VALUES(?1,1,?2,'{}') ON CONFLICT(preset_id) DO "
                                           "UPDATE SET recipe_format=1,recipes_json=excluded.recipes_json",
                                    -1, &st, NULL) == SQLITE_OK;
        if (ok) {
            if (!card)
                sqlite3_bind_text(st, 1, id, -1, SQLITE_STATIC);
            sqlite3_bind_text(st, 2, json, -1, SQLITE_STATIC);
            ok = sqlite3_step(st) == SQLITE_DONE;
        }
        sqlite3_finalize(st);
        free(json);
        if (!ok) {
            rs_log("OrbiSkate: save db: loadout '%s' not saved, retrying: %s", id, sqlite3_errmsg(db));
            events_lock();
            g_loadouts[i].dirty = 1;
            events_unlock();
            return;
        }
        rs_log("OrbiSkate: save db: loadout '%s' saved (%u words)", id, words);
    }
}
