// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Local save database, same SQLite schema as ReSkate (Engine/Core/Storage/save_database.cpp,
// Extension/Profile/database_schema.cpp), so a console save can be opened by the PC build.
#define RS_SAVE_DB_PATH "/data/OrbiSkate/profile.sqlite3"

// Starts the save thread: it creates the database if missing, then reopens and verifies it.
// Never touches the game. Returns 0 if the thread could not be created.
int save_db_start(void);

// Queues one send of a play event for the save thread (thread-safe, never blocks on SQLite).
// Ignored until the database is open and verified.
void save_db_record_play_event(const char *id);
