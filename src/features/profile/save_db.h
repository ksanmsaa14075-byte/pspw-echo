// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

// Local save database, same SQLite schema as ReSkate (Engine/Core/Storage/save_database.cpp,
// Extension/Profile/database_schema.cpp), so a console save can be opened by the PC build.
#define RS_SAVE_DB_PATH "/data/OrbiSkate/profile.sqlite3"

// Starts the save thread: it creates the database if missing, then reopens and verifies it.
// Never touches the game. Returns 0 if the thread could not be created.
int save_db_start(int load_catalog); // load_catalog: parse RS_CHALLENGES_PATH (local_challenges)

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

// Challenge catalog, written on the PC by pc/catalog/challenges.py (ReSkate ChallengeDefinition).
#define RS_CHALLENGES_PATH "/data/OrbiSkate/challenges.json"
typedef struct {
    const char *id, *title_key, *feed_key, *short_description_key, *description_key;
    int optional;
} SaveDbGoal;
typedef struct {
    const char *id, *type, *neighborhood, *title_key, *description_key;
    int kind; // DingoChallengeType_ value: OTS 1, Slam 2, Line 3, Session 4, Stunt 5, OTL 6, Speedline 7
    int available, goal_count;
    const SaveDbGoal *goals;
} SaveDbChallenge;

// The catalog read once by the save thread, immutable afterwards. Returns -1 while loading, else the
// number of challenges (0 without a readable catalog).
int save_db_challenges(const SaveDbChallenge **out);

// Copies up to `max` saved play events and the table revision (bumped on every change).
// Returns -1 while the save thread is still loading, else the number copied (0 without a database).
int save_db_play_events(SaveDbEvent *out, int max, uint32_t *revision);
