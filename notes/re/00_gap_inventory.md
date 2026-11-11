# Gap inventory: what OrbiSkate still lacks against ReSkate (2026-10-25)

Update 2026-11-04 (user report, build `795fa93`): `validated console` for the freecam and noclip binds, the park editor
(SAVE SET / PLACE SET), the console (`tod`, `uiscale`, `freecamfov`, touchpad keyboard) and the Discord status shown
only once the skater is in a level. The Throwdowns host lookup (`throwdown_offline` + `local_player_card`) was not reported.
Several rows below (Hide HUD, Revert Boost, Missions, Park editor, binds, Console) are older than this and already done.

Comparison basis:

- `reference/ReSkate` at **v2.1.2-73** (commit `788eb98`, 2026-10-24), its `README.md` feature list, and the code under
  `Extension/` and `Engine/`.
- OrbiSkate tree at 2026-10-25 (HEAD `10ed9c1`), its [README](../../README.md), `src/features/`, `backend/` and the
  notes already in `notes/re/`.
- No new reverse engineering: this note contains **no address** and adds nothing to `src/build/`. Where a gap depends on a
  missing address, it says so and points at the note that owns it.

Test status vocabulary (same rule as `CLAUDE.md`): `validated console` is only ever a **user report**; nothing gets it
from reading code.

| Status | Meaning |
|---|---|
| `validated console` | A user tested it on the PS4 and reported it working. |
| `written, untested` | Code is in the tree, no console report yet (or a report is missing since a rewrite). |
| `not started` | Nothing in the tree, or only a probe. |
| `N/A PS4` | PC-only by nature (Steam, Win32, D3D12, GPU tiers, EA app). |

Scope follows the project's own roadmap (`CLAUDE.md`): phase 1 offline, phase 2 online, phase 3 mods, phase 4 maps. A gap
below is not automatically a bug: the plugin deliberately ships what works on console first. The point of this note is
that "works" and "complete" are different, and which is which.

---

## 1. Offline (phase 1, closed 2026-10-21)

Phase 1 works on console: offline boot, local profile, hub tiles, quests, neighborhoods, challenges, cosmetics and
loadouts, board wear, news, RIP card, bus stops, placed objects restored after a restart (user reports 2026-10-21 and
2026-10-24). Everything below is **content or comfort ReSkate has and OrbiSkate does not**, not a boot problem.

| # | Missing | ReSkate source | OrbiSkate state | Test status |
|---|---|---|---|---|
| 1 | Throwdowns: offline catalogue and host lookup, so the game's own picker works without a server | `Extension/Throwdowns/native_throwdowns.cpp`, `skate_trick_rule.cpp`, `custom_modes.cpp`, `throwdown_kit.cpp` | Only the mode switches (`throwdown_modes` in `src/features/boot/engine_settings.c`, `settings_throwdowns_timeouts.md`). No catalogue answers. | Switches `written, untested` (never reported); catalogue `not started` |
| 2 | Trainer: physics dials and presets, waypoints, jump/landing trainer, trick speeds, off-board values | `Extension/Trainer/` (`trainer_page.cpp`, `trainer_presets.cpp`, `trainer_waypoint.cpp`) | Game speed (`src/features/skater/skater_api.c`), bails stats and the score HUD (`src/features/skater/score_hud.c`). Tuning needs EBX field names (`skater_physics_tuning.md`). | Game speed and HUD `written, untested`; trainer `not started` |
| 3 | Revert boost (speed bonus on an auto revert or a board bend) | `Extension/Trainer/trainer.cpp` (`revert_boost`, `RevertTuning`), `trainer_page.cpp` | Toggle `revert_boost` on SKATER > CHEATS (`noclip.c`, commits bf387f2, 4ea1cc7). | `written, untested` |
| 4 | Practice markers, and return to the selected marker after a bail | `Trainer/trainer_waypoint.*` | Saved spot, GO THERE, return after a bail (`skater_api.c`, `validé console` for a ground wipeout). Per-map markers and the pause-map waypoint (`trainer_waypoint.cpp`: map POI manager, `model_record`, `model_type`, POI type) not located. | `partly done` |
| 5 | Teleport, and teleport to Freecam | Trainer + Skater teleport | Teleport native found (`skater_teleport.md`): Teleport to Freecam wired, the TRAINER Teleport card still NOT YET. | `probable` |
| 6 | Speed and air HUD (speed, air time, height in a corner) | `Extension/Trainer/trainer_view.cpp` (the skating HUD) | NOT YET row on SANDBOX > MAP & HUD. The line score HUD exists but is not this. | `not started` |
| 7 | Local music player (files, Spotify, YouTube, Plex) through the game's music player | `Extension/Music/`, `SpotifyHelper/` | Local files only: `src/features/music/music.c` plays `/data/OrbiSkate/music/*.ogg and *.wav` on its own sceAudioOut port (config `music`, off by default), NOW PLAYING / QUEUE in ADDONS > MUSIC. Not injected into the game's music player (its audio path, ReSkate `addr::audio_core`, is not reversed on PS4); no switch for the game's music, the player turns it down in the game's audio options. No Spotify / YouTube / Plex, no MP3. | `partial` (untested on console) |
| 8 | Park Editor: place, move, snap, undo, save a selection as a set | `Extension/UI/Overlay/park_editor*.cpp` | BUILD > PARK EDITOR: select, move, turn, snap, copy, delete, undo (`park_editor.c`, placements path), SAVE SET (named, kept as `/data/OrbiSkate/object_sets/<name>.set`) / PLACE SET (selected object and the ones within 4 steps, placed one per tick at the skater), a SAVED SETS list (load, delete), and AT VIEW (selects the object whose origin is nearest the camera centre ray; no physics ray). No native move (see `objects_park_editor.md`). | `written, untested` |
| 9 | Park mods (parks made by others), loaded from the mod layer | `park_previews.cpp`, `Assets/mod_layers.cpp` | BUILD > PARK MODS is NOT YET (it is phase 3 work anyway). | `not started` |
| 10 | Saved objects browser: list, place again, delete, with names | `skate_menu_world.cpp` `saved_objects` | BUILD > SAVED OBJECTS: the two switches, then the level's saved objects (label from the item key, Saved / In the level / Placing...), PLACE AGAIN (restore path) and DELETE (layout + placement tick server delete). No search, no teleport, no clear-all. | Restore path `validated console` (2026-10-24); browser `written, untested` |
| 11 | Rotating parks: a random layout per slot at launch | `World/local_park_rotation.cpp` | MAP > PARKS shows only a NOT YET row. | `not started` |
| 12 | World layers on/off | `World/local_world_layers.cpp` | MAP > LAYERS AND CROWDS is a NOT YET row. | `not started` (phase 3/4 territory) |
| 13 | Population: pedestrians and traffic | `World/local_population_controls.cpp` | `src/features/world/population.c` turns the manager's switches on, logs everything; no car or pedestrian ever appeared (run 2026-10-23, `world_population.md`). | Probe run on console, **no effect observed** |
| 14 | Atmosphere beyond fog: sky, wind, colour grading, post processing | `World/local_atmosphere_controls.cpp`, `visual_environment.cpp`, `atmosphere_menu.cpp` | Fog (mode, distance, colour) and sky / wind multipliers (sky brightness, sun size, cloud speed and opacity, wind strength and turbulence) in `src/features/world/fog.c` (`notes/re/world_atmosphere.md`). The other Sky / Wind fields, chromatic aberration (Filmic, not located) and ReSkate's generic per-property rows are not done; ReSkate has no colour grading. | Fog, sky and wind `written, untested` (off by default) |
| 15 | Replay camera keyframe smoothing (Hermite tangents between keys) | `Extension/ReplayKeyframes/` | Mapping not found in the eboot (`00_triage_world_rendering_throwdowns.md`); NOT YET row. | `not started` |
| 16 | Missions page: search, group filter, start/replay a mission | `progression_menu.cpp` `missions` | PROGRESS > MISSIONS is a NOT YET row. Missions themselves run in game. | `not started` |
| 17 | Hide HUD (`DebugAction::set_game_ui_hidden`) | `skate_menu_settings.cpp` `screen_page` | HIDE HUD tile is NOT YET; no `hide_hud` code anywhere in `src/`. | `not started` |
| 18 | Controller binds for the plugin's own actions (freecam, noclip, boosts, hide HUD, voice, nametags, votes) | `skate_menu_settings.cpp` `binds_page` | SETTINGS > CONTROLS > BINDS is a NOT YET row. | `not started` |
| 19 | Developer console and its commands (`perf`, `ui scale`, `challenges`, `trainer`, session commands…) | `Extension/Console/`, `overlay_console.cpp` | None; the menu is the only surface. | `not started` |
| 20 | Item browser, item origins, developer board and hoodie | `Customization/item_browser.cpp`, `item_origins.cpp`, `developer_board.cpp`, `developer_hoodie.cpp` | Not ported on purpose (`00_offline_inventory.md`, "comfort features"). | `not started` |
| 21 | Build Kit limits and labels (name fallbacks in the Object Browser) | `objects_buildkit_limits.md` reference; ReSkate `local_buildkit_*` | Not ported; only `setting_enable_old_buildkit_object_browser` exists as a dev-menu switch. | `not started` |
| 22 | Breadcrumbs trail (user value type 6) | — (not a ReSkate feature: the game's own value, PS4-specific) | Reversed (`probable`, `00_offline_inventory.md`), not ported: purely visual trail, needs an Any serializer. | `not started` on purpose |
| 23 | Gameplay settings ECS hooks (`gameplay_get/set_*`, `get_bool/set_bool`) | `Extension/Settings/` | Not ported: the save services already persist the values. To port only if a changed gameplay setting stops surviving a restart. | Settings survive a restart: `validated console` (2026-10-21) |
| 24 | Plugin-provided content (grind exit triggers, Board Break, Road Rash, FPV drone, custom throwdown modes) | `Extension/Plugins/`, `contrib/throwdown-kit.md` | No plugin system on PS4: no VM, no manifest, no script API. | `not started`, out of the roadmap |
| 25 | Replay drafts | `Extension/Settings/replay_drafts.cpp`, media catalogue (`profile_replay_drafts.md`) | `src/features/profile/replay_drafts.c`; the mkdir hook was fixed in `bf2ed46`. | `written, untested` (fixed after the last report, never retested) |
| 26 | PC crash guards (`load_error_guard`, `mesh_unload_guard`, `unload_guard`, `texture_handle_limit`, `preset_lookup_guard`) | `Extension/World/*_guard.cpp`, `Customization/preset_lookup_guard.cpp` | Not ported: only if the same crash shows on console. | `N/A PS4` until a crash is reported |
| 27 | Graphics tiers and labels | `Rendering/graphics_labels.cpp`, `local_graphics_controls.cpp` | No graphics tier page on console. | `N/A PS4` |

Not a gap, for the record: OrbiSkate has things ReSkate does not — screen capture to a Motion JPEG AVI in
`/data/OrbiSkate/replays` (`src/features/replay/video_export.c`), render scale, its own Go backend, a SQLite profile in
`/data/OrbiSkate/`, the challenge catalogue generated on PC (`pc/catalog/`), and the 60 fps note tied to Pooka's initfs
instead of a patch.

---

## 2. Online (phase 2)

Validated on console: account and console linking, sessions (browser, host, join, kick, close), UDP relay, other players'
skaters at 20 poses a second, their outfits, their boards and the 16 board bones, shared placed objects, nametags, the
PLAYERS card, the host's map followed by guests, spectating, and player collision. Everything below is missing or
untested.

### 2.1 Other players

| # | Missing | ReSkate source | OrbiSkate state | Test status |
|---|---|---|---|---|
| 28 | Remote skater sounds (rolling, landings, pushes) | `Multiplayer/Remote/native_audio*.cpp`, `audio_capture.h` | Not ported. Reverse started: candidates `0xce12a28` / vtable `0xc145ba0`, why the PC submit does not port as-is | `not started` (RE only, `multiplayer_remote_audio.md`) |
| 29 | Remote visual effects (grinds, dust, sparks) | `Multiplayer/Remote/native_vfx.cpp` | Not started. | `not started` |
| 30 | Lighter far-away players (puppet cost / throttled native evaluation) | `Multiplayer/Remote/puppet_cost.cpp` | Not started: no per-distance throttling in `pose_sync.c`, and the game animates every skater it keeps, near or far (`pose_sync.c:603`). | `not started` |
| 31 | Player visibility distance ("how far away players are still skaters") | `multiplayer_menu.cpp` `multiplayer_display_settings` | No setting; every peer in the relay is spawned. | `not started` |
| 32 | Nametag extras: dots past the distance, friend-only, gradients, role colours | `Hud/custom_nametags.cpp`, `Overlay/nametag_overlay.cpp`, `role_badge.h` | Name and distance only (`src/features/multiplayer/nametags.c`). | Basic labels `validated console`; extras `not started` |

### 2.2 Chat and voice

| # | Missing | ReSkate source | OrbiSkate state | Test status |
|---|---|---|---|---|
| 33 | Text chat itself | `Overlay/chat_overlay.cpp`, `chat_rich.cpp` | `src/features/online/chat.c`: lines in the corner, touchpad opens the system keyboard, session log lines. | `written, untested` (`README.md`: 🧪) |
| 34 | Emotes written as `:name:` | `Overlay/chat_emotes.cpp` | None. | `not started` |
| 35 | Bad-word filter | `multiplayer_menu.cpp` display settings (chat filter toggle) | None. | `not started` |
| 36 | Chat bubbles above skaters, with distance / duration / history sliders | `multiplayer_menu.cpp` display settings | None. Chat only exists in the corner feed. | `not started` |
| 37 | Chat history: a scrollable log beyond what the corner shows | `chat_overlay.cpp` (`multiplayer_chat_history`, the arrivals log and its scroll) | `RS_CHAT_KEEP 16`, no scroll, no log. | `written, untested` |
| 38 | Chat and session commands (`/help`, votes, admin) | `Session/session_commands.cpp`, `Console/commands.cpp` | None. | `not started` |
| 39 | Proximity voice | `Multiplayer/Voice/voice_chat.cpp`, `native_voice.cpp` | `src/features/multiplayer/voice.c`: `sceAudioIn` 16 kHz, mixed into a system audio port by distance, one switch. | `written, untested` (`README.md`: 🧪, port and microphone opened) |
| 40 | Voice settings: range (host), per-player volume, capture device, push-to-talk bind, "talking" indicator | `multiplayer_session.cpp` (`LOBBY VOICE`, `HEARING`, `PLAYER VOLUMES`) | One `Voice chat` toggle and a status string. The PLAYERS card marks a talking peer. | `not started` |
| 41 | Vote yes / no binds (throwdown votes) | `skate_menu_settings.cpp` binds `Vote yes` / `Vote no` | No votes and no binds. | `not started` |

### 2.3 Sessions and backend

OrbiSkate replaced ReSkate's Steam lobbies and dedicated server with its own process (`backend/`): accounts, pairing,
in-memory sessions, UDP relay. That is a design choice; the table lists what exists in ReSkate's model and has no
equivalent here.

| # | Missing | ReSkate source | OrbiSkate state | Test status |
|---|---|---|---|---|
| 42 | Join by code | `multiplayer_lobbies.cpp` `JOIN WITH A CODE` | Browser only (`GET /v1/sessions`); no code, no direct join by id in the UI. | `not started` |
| 43 | Search a lobby by name | `multiplayer_lobby_search` | Filter by map, full, locked; sort by players / name / map. Player-side filters only, no text search. | Browser `validated console`; the individual filters were not reported |
| 44 | Host options: pose rate (TPS), same-map only, visibility (public / friends) | `host_page` `LOBBY SETTINGS`, `WHO CAN JOIN` | Name, capacity, password, map = the host's current travel destination. | `validated console` as shipped; TPS / same-map / visibility `not started` |
| 45 | Map pool and rotation | `Session/session_view.cpp` MAP POOL, `server_map_update.cpp` | None: only "everyone follows the host's map" (`session_map.c`). | Host map `validated console`; pool/rotation `not started` |
| 46 | Dedicated servers (browser, no host console needed) | `Server/` (`server_engine.cpp`, `server_host.cpp`, `server_parks.cpp`) | No dedicated process: every session needs a hosting console (`backend/README.md`). | `not started` |
| 47 | Roles (admin / moderator), tags and badges, YOUR TAG page | `Server/ROLES.md`, `roles.h`, `developer_identity.cpp`, `special_page` | No roles in the backend or the plugin. | `not started` |
| 48 | Bans: ban list, ban by id, ban on a server | `Server/global_bans.cpp`, `multiplayer_session.cpp` `BANS` | Kick only (and a kicked player cannot rejoin that session). | Kick `validated console`; bans `not started` |
| 49 | Server/admin commands | `server_commands.cpp`, `SESSION` SERVER COMMAND card | None. | `not started` |
| 50 | Parties in lobbies and on servers (invite, join, leave, promote) | `Hud/native_party*.cpp`, `Session/party_book.cpp` | None: a session is the party. | `not started` |
| 51 | Co-op challenges | ReSkate multiplayer README | None. | `not started` |
| 52 | Map download when joining a server on a custom map | `Assets/map_download.cpp`, `Overlay/map_download_card.cpp` | Phase 4. | `not started` |
| 53 | Throwdowns with other players (wire, relay, lab, virtual players) | `Throwdowns/throwdown_wire.cpp`, `throwdown_relay.cpp`, `throwdown_lab.cpp`, `virtual_player_names.cpp` | None: throwdowns are offline-only even in a session. | `not started` |
| 54 | Network distances / peer timing / ping / loss per peer | `multiplayer_session.cpp` NETWORK DISTANCES, `debug_page` PEERS | A 5 s rate line in the log; nothing in the menu. | `written, untested` (log only) |
| 55 | Reliable ordering, per-packet authentication, fragmentation | Steam networking (lobbies) or the dedicated server's transport | UDP relay only, unreliable and unordered, up to 1492 B, 60 s HMAC ticket, no per-packet crypto, one socket per process. | As designed; documented in `backend/README.md` |

---

## 3. The menu

The menu is Ex's ImGui overlay built into the plugin (`src/features/debug_ui/menu.cpp`). It follows ReSkate's pages,
names and subtitles, but ships 23 greyed rows and several missing tabs.

### 3.1 Pages and tabs that do not exist

| Missing | ReSkate source | Why |
|---|---|---|
| `PLUGINS` page (one page per installed plugin) | `plugins_page.cpp`, `plugin_overlay.cpp` | No plugin system on PS4 (no VM, no manifest, no UI API). |
| `DEVELOPER` page | `skate_menu_settings.cpp` | ReSkate hides it too (`page_hidden`): not a real gap. |
| ONLINE tabs `VOICE`, `BANS`, `PLAYERS AND CHAT`, `YOUR TAG` | `multiplayer_session.cpp`, `multiplayer_menu.cpp` | Their features do not exist yet (items 33-37, 47-48). |
| Dedicated servers in the ONLINE list | `join_page` SERVERS tab | No dedicated server (item 46). |
| Windowed menu with a mouse, full screen / window choice | `screen_page` MENU STYLE | OrbiSkate draws full screen only. |
| Notifications, message cards, plugin dialogs, item browser overlay, map pictures, park previews | `overlay_notices.cpp`, `message_card.cpp`, `plugin_dialog.cpp`, `item_browser_overlay.cpp`, `menu_map_pictures.cpp`, `park_previews.cpp` | Features above do not exist. |
| Mod manager page (load order, profiles, enable/disable) | `modding_menu.cpp`, `mod_manager_page.inl` | Phase 3. |
| Developer console | `overlay_console.cpp` | Item 19. |

### 3.2 The 23 `NOT YET` rows

All are visible to the player today. None of them has a control behind it.

| Page | Row |
|---|---|
| HOME | HIDE HUD |
| MAP > PARKS | Randomize on launch |
| MAP > TIME AND WEATHER | Post processing |
| MAP > LAYERS AND CROWDS | World layers; Crowds |
| BUILD > PARK EDITOR | Park editor |
| BUILD > PARK MODS | Park mods |
| PROGRESS > MISSIONS | Missions |
| SKATER > FREECAM | Teleport to Freecam |
| SKATER > FREECAM (REPLAY EDITOR card) | Keyframe smoothing |
| SKATER > FIRST PERSON | Third person on foot; First person in the camera cycle; Spring |
| SKATER > CHEATS | Revert Boost |
| SANDBOX > TUNE | Presets and dials |
| SANDBOX > PRACTICE | Return after a bail; Teleport |
| SANDBOX > MAP & HUD | Speed and air HUD |
| MODS | Mods |
| SETTINGS > CONTROLS | Controller binds |
| SETTINGS > SCREEN | Hide game UI |
| SETTINGS > PERFORMANCE | Performance HUD |

### 3.3 Content that exists but is thinner than ReSkate's

These are not "NOT YET" rows: the card is drawn, it just shows less.

| Card | OrbiSkate today | ReSkate |
|---|---|---|
| PROGRESS > CHALLENGES | `N challenges, M fully complete`, then up to 40 rows whose label is the **challenge id**, and `done / total`. No search, no type filter, no hide toggle, no reward. The catalogue only carries localisation keys (`title_key`, `description_key` in `save_db.h`), and the game's string table is not wired, hence the ids. | Search field, type filter, hide/show toggle, readable names and descriptions, goal rows. |
| PROGRESS > BUS STOPS | `Unlock all` toggle, map filter, one row per stop cycling Hidden / Locked / Unlocked (ReSkate `set_bus_stop_state`), `written, untested`. | Same, plus the stop's map as a subtitle. |
| PROGRESS > PROFILE | District levels toggle, then a **read-only** RIP score (score, cap, level). | Editable RIP score (console command), plus the rest of the progression profile. |
| ONLINE > PLAYERS | `Slot 0`…`Slot 7` with a status word and a SPECTATE button; no names (the relay only addresses slots). | Player rows with names, host mark, voice volume, badge. |
| ONLINE > SESSIONS | Name, host, map, players, full/locked, map filter, sort, refresh. | Plus join code, name search, ping, dedicated/server tags, password popup, ban shortcut. |
| MODS | One NOT YET card. | The mod manager and the Thunderstore-installed list. |

### 3.4 The game's own pause menu

- `src/features/profile/hub.c` `replace_store` replaces the Store tab with a **`MOD OPTIONS`** label (key `0x52534d50`)
  because removing Store alone leaves 4 of the 5 items the stack needs. The page behind it is **Social's** `Page_Widget`:
  no owned page yet. Probe line from console 2026-10-22 (`ui_pause_tabs.md`): Store is index 3,
  `n=5 selected=1 | Map, ID_MENU_HUB, (empty), ID_MENU_STORE, ID_MENU_SOCIAL`.
- ReSkate's `NativeMenu/` (`native_menu.cpp`, `native_menu_multiplayer.cpp`, `native_hub.cpp`, `throwdown_menu.cpp`)
  inserts its own pages (MULTIPLAYER, MOD OPTIONS, throwdowns) with real page widgets and hooks the native party UI.
- Status: the Store replacement is `written, untested` as a real page (the tab exists; the page does not). There is no
  native MULTIPLAYER page on PS4 at all.

---

## 4. Cheapest next steps, by value

Ordered by "what a player notices first" against "what it costs". The first two need no new address.

1. **Test chat and voice on console** (items 33, 39). They are written and the last unverified part of phase 2; a log and
   one session answer whether anything on the list above is needed first.
2. **VOICE + PLAYERS AND CHAT tabs** (items 36, 40): settings and rendering only, no game hooks, once voice survives a
   test. Range, per-player volume and bubble sliders are plugin-side.
3. **Challenge names** (3.3): resolve `title_key` through the game's string database. One address to find and document
   first (`à vérifier`), then the card reads like ReSkate's.
4. **Hide HUD + binds** (items 17, 18): both are menu-side once the game's UI-hidden setter and the plugin's action
   dispatch are found; binds also unlock the vote/voice combos.
5. **Remote skater sounds** (item 28): reverse already started, and it is the most audible missing thing in a session.
6. **Throwdowns in session** (item 53) and the offline catalogue (item 1): large; only worth it after a console test shows
   the picker really is empty.

## 5. Where to look

| Area | Files |
|---|---|
| Menu pages and rows | `src/features/debug_ui/menu.cpp` (page enum at the top, one `draw_*_page` per page) |
| Online client | `src/features/online/online.c`, `chat.c`, `ime.c`; `backend/README.md` |
| Remote players | `src/features/multiplayer/` (`pose_sync.c`, `remote_board.c`, `remote_cosmetics.c`, `remote_collision.c`, `nametags.c`, `voice.c`, `spectate.c`) |
| Offline profile | `notes/re/00_offline_inventory.md`, `src/features/profile/save_db*.c` |
| ReSkate references | `reference/ReSkate/Extension/UI/Overlay/skate_menu*.cpp` (pages), `Extension/Multiplayer/`, `Extension/Trainer/`, `Extension/Throwdowns/` |
| Existing open items | `notes/re/00_triage_world_rendering_throwdowns.md` (world, replay keyframes, throwdowns), `notes/re/00_port_130.md` (1.30 only) |

Keep this note current at each console report: flip a `written, untested` to `validated console` (or back), and delete rows
that get implemented rather than leaving them claiming a gap.
