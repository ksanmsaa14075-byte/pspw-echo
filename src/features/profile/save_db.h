// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

// Local save database, same SQLite schema as ReSkate (Engine/Core/Storage/save_database.cpp,
// Extension/Profile/database_schema.cpp), so a console save can be opened by the PC build.
#define RS_SAVE_DB_PATH "/data/OrbiSkate/profile.sqlite3"

// Starts the save thread: it creates the database if missing, then reopens and verifies it.
// Never touches the game. Returns 0 if the thread could not be created.
// flags: SAVE_DB_LOAD_CHALLENGES (download and parse RS_CHALLENGES_PATH), SAVE_DB_LOAD_COSMETICS (RS_COSMETICS_PATH).
#define SAVE_DB_LOAD_CHALLENGES 1
#define SAVE_DB_LOAD_COSMETICS 2
int save_db_start(int flags);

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
// Sets a play event's saved count (same rules; the row is created if missing). at_least: never lowers it.
void save_db_set_play_event_count(const char *id, int count, int at_least);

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

// ponytail: fixed table, raise it if the log reports it full.
#define SAVE_DB_MAX_USER_VALUES 256

// A user value (the game's dingo save service Value). Types are the game's: 1 string, 2 integer, 3 number, 4 bool.
// Services: 0 profile_settings_save, stored as ReSkate's gameplay settings (bools in player_settings('options', key),
// others in ('/settings/gameplay', key)); 1 profile_save and 2 audio_save in ('/settings/<service>', key). Bools of
// services 0 and 1 share 'options' (ReSkate bool_options) and are recorded and returned as service 0.
#define SAVE_DB_USER_SERVICES 3
typedef struct {
    char key[96];
    int32_t service;
    int32_t type;
    int64_t integer; // integer and bool
    double number;
    char text[256];
} SaveDbUserValue;

// Records one value written by the game (thread-safe, never blocks on SQLite). Unchanged values are ignored.
// Returns 0 if the value is not kept (database not loaded, key or text too long, table full).
int save_db_record_user_value(const SaveDbUserValue *v);

// Copies up to `max` saved user values. Returns -1 while loading, else the number copied (0 without a database).
int save_db_user_values(SaveDbUserValue *out, int max);

// Cosmetic presets, as ReSkate's cosmetic_loadouts (recipe_format 1). In memory a loadout is a blob of uint32 words:
//   recipe_count, then per recipe: template_key, template_version, scalar_count, scalars...,
//   item_count, then per item: slot, hash, asset_words (asset bytes + NUL, padded to 4), asset..., param_count, params...
#define SAVE_DB_MAX_LOADOUTS 11 // 10 presets and the RIP Card
// The RIP Card's recipe, kept with the presets in memory but written to ReSkate's player_card table.
#define SAVE_DB_PLAYER_CARD_ID ":player_card"
#define SAVE_DB_MAX_LOADOUT_WORDS 65536
#define SAVE_DB_MAX_LOADOUT_RECIPES 16
// Records one preset (copied; thread-safe). Returns 0 if not kept (database not loaded, bad id, table full).
int save_db_record_loadout(const char *id, const uint32_t *blob, uint32_t words);
// Copies a saved preset into out (max words). Returns its word count, 0 if none or too large, -1 while loading.
int save_db_loadout(const char *id, uint32_t *out, uint32_t max);

// Challenge attempts and receipts, as ReSkate's Store::begin_challenge / finish_challenge (tables challenge_progress,
// challenge_goals, challenge_receipts). Thread-safe, in memory, written by the save thread.
#define SAVE_DB_MAX_CHALLENGE_PROGRESS 512
#define SAVE_DB_MAX_CHALLENGE_GOALS 32
// Returns the new attempt (previous + 1), 0 if refused (database not loaded, bad id, table full).
uint32_t save_db_challenge_begin(const char *id);
// Records the completed goals of `attempt` (merged into the challenge's completed criteria). 0 if refused
// (not begun, stale attempt, conflicting receipt for the same attempt).
int save_db_challenge_end(const char *id, uint32_t attempt, const char *const *goals, int count);
// 1 if `goal` of challenge `id` was completed in a saved attempt (ReSkate challenge_completed_criteria), else 0.
int save_db_challenge_goal_done(const char *id, const char *goal);

// RIP score (table rip_score, ReSkate RipScore). The schema keeps score <= cap, cap > 0 and level >= 1.
typedef struct {
    int64_t score, cap;
    int32_t level;
} SaveDbRipScore;
// Copies the saved RIP score. Returns -1 while loading, 0 without a saved row, else 1.
int save_db_rip_score(SaveDbRipScore *out);
// Sets the RIP score (memory now, flushed to the database by the save thread). 0 if refused: the bounds are the
// table's (0 <= score <= cap <= 1e9, cap >= 1, 1 <= level <= 10000). The next publish_rip_score tick pushes it to the game.
int save_db_set_rip_score(int64_t score, int64_t cap, int32_t level);

// Entitlements (table entitlements, ReSkate Store::entitlement). Granted by unlock_bus_stops (ReSkate's progression
// busstop command). Thread-safe, in memory.
#define SAVE_DB_MAX_ENTITLEMENTS 512
// Saved ownership of an entitlement: 1 owned, 0 not owned, -1 unknown (or the database is not loaded).
int save_db_entitlement(const char *id);
// Saves an entitlement. Returns 0 if refused (database not loaded, bad id, table full).
int save_db_set_entitlement(const char *id, int owned);

// Placed objects (ReSkate's objects.sqlite3, Extension/Objects/placements_store.cpp): one layout per map ("bam",
// "grom", "mpr", "stadium_1"...), item = the build-kit item's lower-case own_bk key, rotation x,y,z,w.
#define RS_PLACEMENTS_DB_PATH "/data/OrbiSkate/objects.sqlite3"
// ponytail: fixed tables, raise them if the log reports a layout not kept.
#define SAVE_DB_MAX_PLACED 2048
#define SAVE_DB_MAX_PLACED_PER_MAP 1024 // ReSkate's limit
typedef struct {
    uint64_t id; // ReSkate layout identity, never an entity handle
    char map[16], item[80];
    float position[3], rotation[4];
} SaveDbPlacedObject;
// Copies up to `max` saved objects of `map`. Returns -1 while loading, else the number copied (0 without a database).
int save_db_placed_objects(const char *map, SaveDbPlacedObject *out, int max);
// Replaces the saved layout of `map` (thread-safe, written by the save thread). Returns 0 if not kept.
int save_db_set_placed_objects(const char *map, const SaveDbPlacedObject *objects, int count);

// Selected skater preset (ReSkate Store::selected_cosmetic_preset, customization.selected_preset_index). Thread-safe.
// The saved index (0 when none was saved, or without a database), -1 while loading.
int save_db_selected_preset(void);
// Saves the index (0..9) if it changed. Returns 0 if refused (database not loaded, bad index).
int save_db_set_selected_preset(int index);

// 1 once the save thread has loaded the database (the get/record functions are live), else 0.
int save_db_ready(void);

// Quest states (table quests, ReSkate Store::quest_state / set_quest_state). Thread-safe, in memory.
#define SAVE_DB_MAX_QUESTS 64
// Saved state of a quest, -1 if none or the database is not loaded.
int save_db_quest(const char *id);
// Saves a quest state (0..6). Returns 0 if refused (database not loaded, bad id, table full).
int save_db_set_quest(const char *id, int state);

// Native profile options (ReSkate Store::native_profile_option): the two cloud groups (locations 1 and 2) of the
// game's profile settings manager (plus location 3: applied gameplay settings), in player_settings('/settings/native_profile_options/<location>', key).
// Kinds: 1 bool, 2 integer, 3 real (JSON types). Thread-safe, in memory.
#define SAVE_DB_MAX_NATIVE_OPTIONS 512
typedef struct {
    char key[96];
    int32_t location, kind;
    double value;
} SaveDbNativeOption;
// Records one option. Returns 0 if not kept (database not loaded, bad location, kind or key, table full).
int save_db_record_native_option(const SaveDbNativeOption *o);
// Saved option of `key`: 1 found (copied to out), 0 none, -1 while loading.
int save_db_native_option(int location, const char *key, SaveDbNativeOption *out);
// Copies up to `max` options of `location` to out. Returns their number, -1 while loading.
int save_db_native_list(int location, SaveDbNativeOption *out, int max);

// Cosmetic catalog, written on the PC by pc/catalog/cosmetics.py (ReSkate content_cache::Catalogs items, reserved()).
#define RS_COSMETICS_PATH "/data/OrbiSkate/cosmetics.json"
typedef struct {
    const char *key; // lower-case own_ asset key; the list is sorted by it (strcmp)
    const char *title, *description, *rarity_id, *group, *browser_category, *object_type; // NULL when absent
    int reserved; // not owned by a new profile (bought or granted live)
} SaveDbCosmetic;
// The catalog read once by the save thread, immutable afterwards. Returns -1 while loading, else the number of items
// (0 without a readable catalog).
int save_db_cosmetics(const SaveDbCosmetic **out);

// Build-kit categories of cosmetics.json (ReSkate content_cache::ObjectCategory), in record order.
typedef struct {
    const char *id, *title;
    uint32_t priority;
} SaveDbObjectGroup;
typedef struct {
    const char *id, *title;
    uint32_t priority;
    int quick_drop; // listed by the Object Browser ("qdbuildkit")
    int group_count;
    const SaveDbObjectGroup *groups;
} SaveDbObjectCategory;
// Same life cycle as save_db_cosmetics: -1 while loading, else the number of categories.
int save_db_object_categories(const SaveDbObjectCategory **out);
