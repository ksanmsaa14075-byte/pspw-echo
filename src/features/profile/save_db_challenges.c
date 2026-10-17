// SPDX-License-Identifier: GPL-3.0-or-later

#include "features/profile/save_db_internal.h"

// ---- Challenge progress ----------------------------------------------------------------------
// ReSkate Store::begin_challenge / finish_challenge. One malloc'd record per challenge ever begun.

typedef struct {
    char id[64];
    uint32_t attempt, receipt_attempt;
    int goal_count, receipt_count;
    char goals[SAVE_DB_MAX_CHALLENGE_GOALS][64];   // completed criteria, all attempts (challenge_goals)
    char receipt[SAVE_DB_MAX_CHALLENGE_GOALS][64]; // criteria of the receipt (challenge_receipts.goals_json)
    uint8_t dirty;
} ChallengeProgress;
static ChallengeProgress *g_progress[SAVE_DB_MAX_CHALLENGE_PROGRESS];
static int g_progress_count;

static ChallengeProgress *find_progress(const char *id, int create) {
    for (int i = 0; i < g_progress_count; i++)
        if (strcmp(g_progress[i]->id, id) == 0)
            return g_progress[i];
    if (!create || g_progress_count == SAVE_DB_MAX_CHALLENGE_PROGRESS)
        return NULL;
    ChallengeProgress *p = calloc(1, sizeof(*p));
    if (p) {
        strcpy(p->id, id);
        g_progress[g_progress_count++] = p;
    }
    return p;
}

static int add_goal(char list[][64], int *count, const char *goal) {
    for (int i = 0; i < *count; i++)
        if (strcmp(list[i], goal) == 0)
            return 1;
    if (*count == SAVE_DB_MAX_CHALLENGE_GOALS || strlen(goal) >= 64)
        return 0;
    strcpy(list[(*count)++], goal);
    return 1;
}

uint32_t save_db_challenge_begin(const char *id) {
    if (g_events_state != 1 || !valid_id(id))
        return 0;
    events_lock();
    ChallengeProgress *p = find_progress(id, 1);
    uint32_t attempt = p && p->attempt < 0xfffffffeu ? ++p->attempt : 0;
    if (attempt)
        p->dirty = 1;
    events_unlock();
    return attempt;
}

int save_db_challenge_end(const char *id, uint32_t attempt, const char *const *goals, int count) {
    if (g_events_state != 1 || !valid_id(id) || count < 0 || count > SAVE_DB_MAX_CHALLENGE_GOALS)
        return 0;
    char submitted[SAVE_DB_MAX_CHALLENGE_GOALS][64];
    int n = 0, ok = 1;
    for (int i = 0; ok && i < count; i++)
        ok = valid_id(goals[i]) && add_goal(submitted, &n, goals[i]);
    events_lock();
    ChallengeProgress *p = ok ? find_progress(id, 0) : NULL;
    ok = p && attempt && p->attempt == attempt;
    if (ok && p->receipt_attempt == attempt) { // same completion delivered again: must not conflict
        ok = p->receipt_count == n;
        for (int i = 0; ok && i < n; i++) {
            int found = 0;
            for (int j = 0; j < p->receipt_count; j++)
                found |= strcmp(p->receipt[j], submitted[i]) == 0;
            ok = found;
        }
    } else if (ok) {
        for (int i = 0; ok && i < n; i++)
            ok = add_goal(p->goals, &p->goal_count, submitted[i]);
        memcpy(p->receipt, submitted, sizeof(submitted));
        p->receipt_count = n;
        p->receipt_attempt = attempt;
        p->dirty = 1;
    }
    events_unlock();
    return ok;
}

void load_challenge_progress(sqlite3 *db) {
    sqlite3_stmt *st = NULL;
    int ok = sqlite3_prepare_v2(db,
                                "SELECT p.challenge_id,p.attempt,'g',g.goal_id FROM challenge_progress p "
                                "LEFT JOIN challenge_goals g USING(challenge_id) "
                                "UNION ALL SELECT r.challenge_id,r.attempt,'r',j.value FROM challenge_receipts r, "
                                "json_each(r.goals_json) j",
                                -1, &st, NULL) == SQLITE_OK;
    if (!ok) {
        rs_log("OrbiSkate: save db: cannot read challenge progress: %s", sqlite3_errmsg(db));
        return;
    }
    events_lock();
    while (sqlite3_step(st) == SQLITE_ROW) {
        const char *id = (const char *)sqlite3_column_text(st, 0);
        const char *kind = (const char *)sqlite3_column_text(st, 2);
        const char *goal = (const char *)sqlite3_column_text(st, 3);
        ChallengeProgress *p = id && valid_id(id) ? find_progress(id, 1) : NULL;
        if (!p)
            continue;
        uint32_t attempt = (uint32_t)sqlite3_column_int64(st, 1);
        if (kind[0] == 'g') {
            p->attempt = attempt;
            if (goal)
                add_goal(p->goals, &p->goal_count, goal);
        } else {
            p->receipt_attempt = attempt;
            if (goal)
                add_goal(p->receipt, &p->receipt_count, goal);
        }
    }
    int n = g_progress_count;
    events_unlock();
    sqlite3_finalize(st);
    rs_log("OrbiSkate: save db: %d challenge progress record(s) loaded", n);
}

static char *goals_json(char list[][64], int n) {
    char *buf = malloc(64 * 2 * SAVE_DB_MAX_CHALLENGE_GOALS + 64);
    size_t len = 0, cap = 64 * 2 * SAVE_DB_MAX_CHALLENGE_GOALS + 64;
    int ok = buf != NULL;
    sdb_put(buf, cap, &len, &ok, "[");
    for (int i = 0; i < n; i++) {
        sdb_put(buf, cap, &len, &ok, i ? ",\"" : "\"");
        for (const char *c = list[i]; *c; c++)
            sdb_put(buf, cap, &len, &ok, *c == '"' || *c == '\\' ? "\\%c" : "%c", *c);
        sdb_put(buf, cap, &len, &ok, "\"");
    }
    sdb_put(buf, cap, &len, &ok, "]");
    if (!ok) {
        free(buf);
        return NULL;
    }
    return buf;
}

void flush_challenge_progress(sqlite3 *db) {
    static ChallengeProgress copy;
    for (int i = 0;; i++) {
        events_lock();
        if (i >= g_progress_count) {
            events_unlock();
            return;
        }
        int dirty = g_progress[i]->dirty;
        if (dirty) {
            copy = *g_progress[i];
            g_progress[i]->dirty = 0;
        }
        events_unlock();
        if (!dirty)
            continue;
        char *receipt = copy.receipt_attempt ? goals_json(copy.receipt, copy.receipt_count) : NULL;
        sqlite3_stmt *st = NULL;
        char attempt[16], receipt_attempt[16];
        snprintf(attempt, sizeof(attempt), "%u", copy.attempt);
        snprintf(receipt_attempt, sizeof(receipt_attempt), "%u", copy.receipt_attempt);
        int ok = sdb_exec(db, "BEGIN IMMEDIATE") &&
                 sqlite3_prepare_v2(db,
                                    "INSERT INTO challenge_progress VALUES(?1,?2,'{}') ON CONFLICT(challenge_id) DO UPDATE "
                                    "SET attempt=excluded.attempt",
                                    -1, &st, NULL) == SQLITE_OK;
        if (ok) {
            sqlite3_bind_text(st, 1, copy.id, -1, SQLITE_STATIC);
            sqlite3_bind_int64(st, 2, copy.attempt);
            ok = sqlite3_step(st) == SQLITE_DONE;
        }
        sqlite3_finalize(st);
        st = NULL;
        ok = ok && sqlite3_prepare_v2(db, "DELETE FROM challenge_goals WHERE challenge_id=?1", -1, &st, NULL) == SQLITE_OK;
        if (ok) {
            sqlite3_bind_text(st, 1, copy.id, -1, SQLITE_STATIC);
            ok = sqlite3_step(st) == SQLITE_DONE;
        }
        sqlite3_finalize(st);
        st = NULL;
        ok = ok && sqlite3_prepare_v2(db, "INSERT INTO challenge_goals VALUES(?1,?2,?3)", -1, &st, NULL) == SQLITE_OK;
        for (int g = 0; ok && g < copy.goal_count; g++) {
            sqlite3_bind_text(st, 1, copy.id, -1, SQLITE_STATIC);
            sqlite3_bind_text(st, 2, copy.goals[g], -1, SQLITE_STATIC);
            sqlite3_bind_int(st, 3, g);
            ok = sqlite3_step(st) == SQLITE_DONE;
            sqlite3_reset(st);
        }
        sqlite3_finalize(st);
        st = NULL;
        if (ok && copy.receipt_attempt) {
            ok = receipt && sqlite3_prepare_v2(db,
                                               "INSERT INTO challenge_receipts VALUES(?1,?2,'committed',?3,'[]','{}') "
                                               "ON CONFLICT(challenge_id) DO UPDATE SET attempt=excluded.attempt,"
                                               "goals_json=excluded.goals_json",
                                               -1, &st, NULL) == SQLITE_OK;
            if (ok) {
                sqlite3_bind_text(st, 1, copy.id, -1, SQLITE_STATIC);
                sqlite3_bind_int64(st, 2, copy.receipt_attempt);
                sqlite3_bind_text(st, 3, receipt, -1, SQLITE_STATIC);
                ok = sqlite3_step(st) == SQLITE_DONE;
            }
            sqlite3_finalize(st);
        }
        free(receipt);
        ok = ok && sdb_exec(db, "COMMIT");
        if (!ok) {
            rs_log("OrbiSkate: save db: challenge '%s' not saved, retrying: %s", copy.id, sqlite3_errmsg(db));
            sdb_exec(db, "ROLLBACK");
            events_lock();
            g_progress[i]->dirty = 1;
            events_unlock();
            return;
        }
        rs_log("OrbiSkate: save db: challenge '%s' saved (attempt %s, %d goal(s), receipt attempt %s)", copy.id, attempt,
               copy.goal_count, receipt_attempt);
    }
}

// ---- Challenge catalog -----------------------------------------------------------------------
// RS_CHALLENGES_PATH parsed with SQLite's JSON functions, so the save thread (the only SQLite user)
// loads it. Strings are allocated once and never freed: the game keeps reading them.

static const SaveDbChallenge *g_challenges;
volatile int g_challenge_count = -1;

int save_db_challenges(const SaveDbChallenge **out) {
    int n = g_challenge_count;
    __sync_synchronize(); // g_challenges is complete before the count is published
    *out = g_challenges;
    return n;
}

static char *read_file(const char *path) {
    int32_t fd = sceKernelOpen(path, RS_O_RDONLY, 0);
    if (fd < 0)
        return NULL;
    off_t size = sceKernelLseek(fd, 0, RS_SEEK_END);
    char *text = size > 0 && size < (64 << 20) ? malloc((size_t)size + 1) : NULL;
    if (text && (int64_t)sceKernelPread(fd, text, (size_t)size, 0) == size) {
        text[size] = 0;
    } else {
        free(text);
        text = NULL;
    }
    sceKernelClose(fd);
    return text;
}

static const char *dup_column(sqlite3_stmt *st, int i) {
    const char *s = (const char *)sqlite3_column_text(st, i);
    return strdup(s ? s : "");
}

// One row per goal, ordered by challenge: challenges without goals are left out, as ReSkate's add_challenge.
int load_challenges(sqlite3 *db) {
    static const char *const types[] = {"OTS", "Slam", "Line", "Session", "Stunt", "OTL", "Speedline"};
    char *json = read_file(RS_CHALLENGES_PATH);
    if (!json) {
        rs_log("OrbiSkate: challenges: cannot read %s, no local challenges", RS_CHALLENGES_PATH);
        return 0;
    }
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db,
                           "SELECT c.key,json_extract(c.value,'$.type'),json_extract(c.value,'$.neighborhood'),"
                           "json_extract(c.value,'$.title_key'),json_extract(c.value,'$.description_key'),"
                           "json_extract(c.value,'$.available'),json_extract(g.value,'$.id'),json_extract(g.value,'$.title_key'),"
                           "json_extract(g.value,'$.feed_key'),json_extract(g.value,'$.short_description_key'),"
                           "json_extract(g.value,'$.description_key'),json_extract(g.value,'$.optional') "
                           "FROM json_each(?1) c, json_each(c.value,'$.goals') g ORDER BY c.key, g.key",
                           -1, &st, NULL) != SQLITE_OK) {
        rs_log("OrbiSkate: challenges: %s", sqlite3_errmsg(db));
        free(json);
        return 0;
    }
    sqlite3_bind_text(st, 1, json, -1, SQLITE_STATIC);
    int rows = 0, rc;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW)
        rows++;
    SaveDbChallenge *list = rc == SQLITE_DONE ? calloc((size_t)rows + 1, sizeof(*list)) : NULL;
    SaveDbGoal *goals = list ? calloc((size_t)rows + 1, sizeof(*goals)) : NULL;
    int n = 0, g = 0, skipped = 0;
    sqlite3_reset(st);
    while (goals && sqlite3_step(st) == SQLITE_ROW) {
        const char *id = (const char *)sqlite3_column_text(st, 0), *type = (const char *)sqlite3_column_text(st, 1);
        if (!id || !type || !sqlite3_column_text(st, 6))
            continue;
        if (!n || strcmp(list[n - 1].id, id) != 0) {
            size_t t = 0;
            while (t < sizeof(types) / sizeof(types[0]) && strcmp(types[t], type) != 0)
                t++;
            if (t == sizeof(types) / sizeof(types[0])) { // no DingoChallengeType_ for it (counted once per goal row)
                skipped++;
                continue;
            }
            list[n++] = (SaveDbChallenge){dup_column(st, 0), types[t], dup_column(st, 2), dup_column(st, 3),
                                          dup_column(st, 4), (int)t + 1, sqlite3_column_int(st, 5), 0, &goals[g]};
        }
        list[n - 1].goal_count++;
        goals[g++] = (SaveDbGoal){dup_column(st, 6), dup_column(st, 7), dup_column(st, 8),
                                  dup_column(st, 9), dup_column(st, 10), sqlite3_column_int(st, 11)};
    }
    sqlite3_finalize(st);
    free(json);
    if (!goals) {
        rs_log("OrbiSkate: challenges: %s is not a valid catalog: %s", RS_CHALLENGES_PATH, sqlite3_errmsg(db));
        free(list);
        return 0;
    }
    g_challenges = list;
    rs_log("OrbiSkate: challenges: %d loaded from %s (%d goal rows, %d goal rows of an unknown type skipped)", n,
           RS_CHALLENGES_PATH, rows, skipped);
    return n;
}
