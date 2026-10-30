// SPDX-License-Identifier: GPL-3.0-or-later
// Shared by the save database files (save_db*.c): the save thread is the only SQLite user; the game hooks only
// touch the in-memory tables under the common lock.
#pragma once

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <orbis/libkernel.h>
#include <sqlite3.h>

#include "core/download.h"
#include "features/profile/save_db.h"
#include "plugin/log.h"

#define RS_SAVE_DIR "/data/OrbiSkate"
#define RS_SAVE_TMP RS_SAVE_DB_PATH ".new"
#define RS_SAVE_STACK_SIZE (256u * 1024u)
// FreeBSD open flags and sceKernel error code.
#define RS_O_RDONLY 0x0000
#define RS_O_RDWR 0x0002
#define RS_O_CREAT 0x0200
#define RS_O_EXCL 0x0800
#define RS_SEEK_END 2
#define RS_KERNEL_ENOENT ((int32_t)0x80020002)

// save_db.c: common lock and load state (0 loading, 1 loaded, -1 no database), SQLite and text helpers.
extern volatile int g_events_lock;
extern volatile int g_events_state;
void events_lock(void);
void events_unlock(void);
int sdb_exec(sqlite3 *db, const char *sql);
int64_t sdb_query(sqlite3 *db, const char *sql, const char *text);
sqlite3 *open_db(const char *path, int flags);
int valid_id(const char *id);
int sdb_create(const char *path, const char *tmp, const char *kind, const char *const *tables, int count,
               const char *seed);
int sdb_verify(const char *path, const char *kind, int count);
void sdb_put(char *buf, size_t cap, size_t *len, int *ok, const char *fmt, ...) __attribute__((format(printf, 5, 6)));
char *sdb_read_file(const char *path);
void sdb_put_words(char *buf, size_t cap, size_t *len, int *ok, const uint32_t *w, uint32_t n);

// One load (save thread, at start) and one flush (save thread, every second) per table.
void load_play_events(sqlite3 *db);
void flush_play_events(sqlite3 *db);
void load_user_values(sqlite3 *db);
void flush_user_values(sqlite3 *db);
void load_loadouts(sqlite3 *db);
void flush_loadouts(sqlite3 *db);
void load_challenge_progress(sqlite3 *db);
void flush_challenge_progress(sqlite3 *db);
void load_quests(sqlite3 *db);
void flush_quests(sqlite3 *db);
void load_rip_score(sqlite3 *db);
void flush_rip_score(sqlite3 *db);
void load_selected_preset(sqlite3 *db);
void flush_selected_preset(sqlite3 *db);
void load_entitlements(sqlite3 *db);
void flush_entitlements(sqlite3 *db);
void load_native_options(sqlite3 *db);
void flush_native_options(sqlite3 *db);
sqlite3 *open_placements(void);
void flush_placements(sqlite3 *db);

// save_db_challenges.c: the challenge catalog, loaded by the save thread before the database.
extern volatile int g_challenge_count;
int load_challenges(sqlite3 *db);
void load_cosmetics(sqlite3 *db);
