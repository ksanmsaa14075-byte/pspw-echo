# Local profile storage format (PC ↔ PS4 compatibility)

Goal: the PS4 plugin reads and writes **exactly** the ReSkate PC profile format, so that a profile file
can be copied between PC and PS4 as is.

Source: `reference/ReSkate` v1.1.3 (profile files changed in v2.0.2: `local_profile_store.cpp` +98 lines, `local_profile_preferences.cpp` +117, `local_profile.h`, `local_profile_world.cpp`; this note was **not** re-read against them). Files: `Extension/Profile/local_profile.cpp`, `database_schema.cpp`,
`database_codec.cpp`, `Engine/Core/Storage/save_database.cpp`.

## Files

| PC (ReSkate) | PS4 (proposed) |
|---|---|
| `%LOCALAPPDATA%\ReSkate\profiles\offline\reskate.sqlite3` (`profile::default_path()`) | `/data/ReSkate/profiles/offline/reskate.sqlite3` |
| `reskate.defaults.json` beside the DLL (defaults for a new profile) | `/data/ReSkate/reskate.defaults.json` |
| placements: separate database with `placement_schema()` | same, next to the profile |

## Container

- SQLite. ReSkate embeds **SQLite 3.53.4** (`External/sqlite/sqlite3.c`, amalgamation, can be compiled for PS4).
- `PRAGMA application_id = 0x52534b54` ("RSKT"), `PRAGMA user_version = 1`. Both are checked on open.
- Tables are `STRICT` (needs SQLite ≥ 3.37) and mostly `WITHOUT ROWID`. `json_valid()` CHECK constraints (JSON1, built in).
- Journal: creation and backups use `journal_mode=DELETE`, `synchronous=EXTRA`. A live session uses `journal_mode=WAL`, `synchronous=FULL`,
  `foreign_keys=ON`, `wal_autocheckpoint=256`, `journal_size_limit=1048576`, `max_page_count=16384`.
  Before reuse, ReSkate treats leftover `-wal/-shm/-journal` files as recovery state.
- **PS4 plan (decided):** open with `PRAGMA locking_mode=EXCLUSIVE` **before** `PRAGMA journal_mode=WAL`.
  In exclusive locking mode SQLite keeps the WAL index in heap memory and creates **no `-shm` file** (no mmap needed).
  The plugin is the only writer, so exclusivity costs nothing. Fallback if WAL cannot be enabled (the pragma returns another
  mode, or an I/O error): `journal_mode=DELETE`, `synchronous=EXTRA`, like ReSkate's own creation/backup path.
  Log which mode is active.
- Compatibility: the `.sqlite3` file stays the same format in both modes. Before closing (and before any copy to/from PC),
  run `PRAGMA wal_checkpoint(TRUNCATE)` so the main file is complete and the `-wal` file is empty. The PC re-enables WAL itself.
  Leftover `-wal` files are recovery state on both sides (same rule as ReSkate).

## Schema "profile" (`database_schema.cpp`, `document_schema = 1`)

| Table | Columns (key first) | Notes |
|---|---|---|
| `profile_meta` | `id`=1, `revision` TEXT, `defaults_version` INT, `neighborhood_rank_cap` INT (1..10000), `document_schema`=1 | single row |
| `player_settings` | (`scope`, `name`), `value_json` | settings, bindings, graphics, gameplay, native options |
| `inventory` | (`kind` ∈ cosmetic/object, `item_id`), `owned` 0/1 | |
| `cosmetic_loadouts` | `preset_id`, `recipe_format`=1, `recipes_json`, `extensions_json` | |
| `player_card` | `id`=1, `recipe_format`=1, `recipes_json`, `extensions_json` | |
| `quests` | `quest_id`, `state` 0..6 | |
| **`play_events`** | `event_id`, `context` TEXT, `timestamp` **TEXT** (decimal u64, `std::to_string`), `event_count` INT 0..2^31-1 | maps 1:1 to the native event record |
| **`entitlements`** | `entitlement_id`, `owned` 0/1 | answers `has_entitlement` |
| `neighborhood_ranks` | `neighborhood_id`, `rank` 0..10000 | |
| `rip_score` | `id`=1, `score`, `cap`, `level`, `extensions_json` | |
| `challenge_progress` / `challenge_goals` / `challenge_receipts` | see SQL | FK with cascade |
| `catalog_entries` | (`catalog` ∈ cosmetic/object/challenge, `item_id`), `definition_json` | content cache copy |
| `profile_extensions` | `section`, `value_json` | ReSkate-specific sections |

The exact `CREATE TABLE` statements are in `database_schema.cpp`. The PS4 must use them **verbatim**.
The table order and the per-table `key_columns` (the number after the column list) define `row_key()`.

## Mapping to native structures (PS4 1.25)

| Profile data | Native consumer | PS4 note |
|---|---|---|
| `play_events` row | `NativeEvent` {id, context, timestamp u64, count i32}, 0x40 B | identical on PS4, see `profile_play_events.md` |
| `entitlements` row | answered by the `has_entitlement` hook | `rs_has_entitlement` `0x02ef52c0`, see `profile_entitlements.md` |

## Porting decision

Port `save_database.cpp` (SQLite access, schema creation, validation, atomic patch/commit) and `database_codec.cpp`
(document ↔ tables) to the plugin, minus Win32 (`std::filesystem`/wide paths → POSIX paths under `/data/ReSkate/`).
Do **not** invent a PS4-specific format. Open points, for when the plugin is written: confirm on console that WAL + `EXCLUSIVE` works on `/data`, file locking
(ReSkate assumes a single writer), and `revision` handling when a PC-edited file is copied in.
