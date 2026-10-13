// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

// Local save database, same SQLite schema as ReSkate (Engine/Core/Storage/save_database.cpp,
// Extension/Profile/database_schema.cpp), so a console save can be opened by the PC build.
#define RS_SAVE_DB_PATH "/data/OrbiSkate/profile.sqlite3"

// Starts the save thread: it creates the database if missing, then reopens and verifies it.
// Never touches the game. Returns 0 if the thread could not be created.
int save_db_start(void);

// ponytail: fixed table, raise it if the log reports it full.
#define SAVE_DB_MAX_EVENTS 256

// A saved play event, as ReSkate PlayEvent (Extension/Profile/local_profile.h).
typedef struct {
    char id[96];
    char context[64];
    uint64_t timestamp;
    int32_t count;
} SaveDbEvent;

// Counts one send of a play event (thread-safe, never blocks on SQLite). The save thread writes it
// within a second. Ignored until the database is loaded.
void save_db_record_play_event(const char *id);

// Copies up to `max` saved play events and the table revision (bumped on every change).
// Returns -1 while the save thread is still loading, else the number copied (0 without a database).
int save_db_play_events(SaveDbEvent *out, int max, uint32_t *revision);
