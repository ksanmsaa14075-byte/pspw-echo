# Gap inventory: what OrbiSkate still lacks against ReSkate (2026-11-11)

Audit of 2026-11-11: every row of the previous version (2026-10-25, patched 2026-11-04) was re-checked against the code
(`src/features/`, `src/runtime/`, `src/features/debug_ui/menu.cpp`), the `git log` and the README. Rows that are now
implemented were deleted; row numbers were kept so older references still resolve (gaps in the numbering are deleted rows).

Comparison basis:

- `reference/ReSkate` at **v2.1.4-5** (submodule bump `d860c0a`), its `README.md` feature list, and the code under
  `Extension/` and `Engine/`.
- OrbiSkate tree at 2026-11-11 (HEAD `eb95e46`), its [README](../../README.md), `src/features/`, `backend/` and the
  notes already in `notes/re/`.
- No new reverse engineering: this note contains **no address** and adds nothing to `src/build/`. Where a gap depends on a
  missing address, it says so and points at the note that owns it.

Test status vocabulary (same rule as `CLAUDE.md`): `validated console` is only ever a **user report**; nothing gets it
from reading code.

| Status | Meaning |
|---|---|
| `validated console` | A user tested it on the PS4 and reported it working. |
| `written, untested` | Code is in the tree, no console report yet (or a report is missing since a rewrite). |
| `not started` | Nothing in the tree, or only a probe or a study. |
| `deprioritized` | Written or planned, but the user decided it is not useful for now. Not a gap. |
| `N/A PS4` | PC-only by nature (Steam, Win32, D3D12, GPU tiers, EA app). |

Scope follows the project's own roadmap (`CLAUDE.md`): phase 1 offline, phase 2 online, phase 3 mods, phase 4 maps. A gap
below is not automatically a bug: the plugin deliberately ships what works on console first.

Done and removed from the gap lists (validated console unless noted): rotating parks (`park_randomize`, 2026-11-01), world
layers (tab lists the level's switchable references, Default / On / Off; functional per the user), replay keyframe
smoothing (2026-11-01), Hide HUD (home tile and SETTINGS > SCREEN), the developer console and its commands (2026-11-04),
text chat and session log (README: works on console), teleport and return after a bail (`skater_teleport.md`), film grain
and vignette (2026-10-31), challenge names (`progression_string_get.md`, 2026-11-01), freecam and noclip binds (2026-11-04).
The speed and air HUD exists (`speed_hud`, SANDBOX > MAP & HUD, imperial option) but has no console report on file.

Not a gap: **population** (pedestrians and traffic) having no visible effect is expected on PS4 (EA turned moving cars and
pedestrians off; `world_population.md`). The `Crowds` row stays greyed by design.

---

## 1. Offline (phase 1)

Phase 1 works on console: offline boot, local profile, hub tiles, quests, neighborhoods, challenges, cosmetics and
loadouts, board wear, news, RIP card, bus stops, placed objects restored after a restart. What remains is **content or
comfort ReSkate has and OrbiSkate does not**.

| # | Missing | ReSkate source | OrbiSkate state | Test status |
|---|---|---|---|---|
| 1 | Throwdowns: plugin modes (custom rules, kit) on top of the offline catalogue | `Extension/Throwdowns/native_throwdowns.cpp`, `skate_trick_rule.cpp`, `custom_modes.cpp`, `throwdown_kit.cpp` | `throwdown_offline` (config 1) answers the catalogue, "others allowed" and the UI player lookup (`src/features/throwdowns/`); mode switches in `engine_settings.c`. No custom modes. | Catalogue and host lookup `written, untested` (the host lookup was not reported); custom modes `not started` |
| 2 | Trainer: physics dials and presets, per-map waypoints, jump/landing trainer, trick speeds, off-board values | `Extension/Trainer/` (`trainer_page.cpp`, `trainer_presets.cpp`, `trainer_waypoint.cpp`) | Game speed, score HUD, speed HUD, saved spot + GO THERE, return after a bail, console `tp`. SANDBOX > TUNE "Presets and dials" is a greyed row: the tuning asset layout matches PC but the field names are absent from the eboot (`skater_physics_tuning.md`). | Teleport and return after a bail `validated console`; game speed, HUD `written, untested`; dials and presets `not started` |
| 4 | Per-map practice markers and the pause-map waypoint | `Trainer/trainer_waypoint.*` | The single saved spot exists. The map POI manager, `model_record`, `model_type` and POI type are not located. | `not started` |
| 7 | Music through the game's own music player, Spotify / YouTube / Plex | `Extension/Music/`, `SpotifyHelper/` | Local `.ogg` / `.wav` player on its own audio port (`music.c`, config `music` 0) plus the native music screen offline (`music_ui.c`, config `music_ui` 1). The game's audio path (`audio_core`) is not reversed; no MP3, no streaming services. | `partial`, `written, untested` |
| 8 | Park Editor: viewport pick, native move, named and persisted sets | `Extension/UI/Overlay/park_editor*.cpp` | BUILD > PARK EDITOR: select, move, turn, snap, copy, delete, undo (`park_editor.c`); SAVE SET / PLACE SET in memory only. | SAVE SET / PLACE SET `validated console` (2026-11-04); the rest `written, untested` |
| 9 | Park mods (parks made by others), loaded from the mod layer | `park_previews.cpp`, `Assets/mod_layers.cpp` | BUILD > PARK MODS greyed `NOT YET`. Depends on phase 3. | `not started` |
| 10 | Saved objects browser: search, teleport, clear all | `skate_menu_world.cpp` `saved_objects` | Browser with PLACE AGAIN and DELETE exists. | Restore path `validated console` (2026-10-24); browser `written, untested` |
| 14 | Atmosphere: the other Sky / Wind fields, chromatic aberration | `World/local_atmosphere_controls.cpp`, `visual_environment.cpp`, `atmosphere_menu.cpp` | Fog (`fog`, off), sky and wind multipliers (`atmosphere`, on) in `fog.c`; film grain and vignette. Chromatic aberration not located; ReSkate's generic per-property rows not done. | Film grain, vignette `validated console` (2026-10-31); fog, sky, wind `written, untested` |
| 16 | Missions: start / replay a mission | `progression_menu.cpp` `missions` | PROGRESS > MISSIONS lists missions (group, search, Done / Not done, `written, untested`). "Start a mission" is greyed `NOT YET`: needs `activateQuests` (`progression_mission_start.md`). | List `written, untested`; start `not started` |
| 18 | Binds for the remaining plugin actions | `skate_menu_settings.cpp` `binds_page` | Present: push to talk, voice mute, nametags, nametag dots, freecam, noclip. Missing: hide HUD, challenges, time of day, first person, no bail, freecam controller, teleport to freecam, forward / up velocity boosts, off-board up, vote yes / no. | Freecam, noclip binds `validated console` (2026-11-04); the rest `not started` |
| 20 | Developer board and hoodie | `Customization/developer_board.cpp`, `developer_hoodie.cpp` | Not ported (needs mod content, phase 3). The item browser itself exists (SKATER > OUTFIT > ITEM BROWSER, origins GAME / STORE). | Browser `written, untested`; board and hoodie `not started` |
| 21 | Build Kit limits and labels (name fallbacks in the Object Browser) | `objects_buildkit_limits.md`; ReSkate `local_buildkit_*` | Not ported; only `setting_enable_old_buildkit_object_browser` exists. | `not started` |
| 22 | Breadcrumbs trail (user value type 6) | not a ReSkate feature (PS4-specific game value) | Reversed (`probable`, `00_offline_inventory.md`), not ported: visual only, needs an Any serializer. | `not started` on purpose |
| 23 | Gameplay settings ECS hooks (`gameplay_get/set_*`, `get_bool/set_bool`) | `Extension/Settings/` | Not needed: the save services already persist the values. | Settings survive a restart: `validated console` (2026-10-21, 2026-10-29) |
| 24 | Plugin-provided content (grind exit triggers, Board Break, Road Rash, FPV drone, custom throwdown modes) | `Extension/Plugins/`, `contrib/throwdown-kit.md` | No plugin system on PS4: no VM, no manifest, no script API. | `not started`, out of the roadmap |
| 25 | Replay drafts | `Extension/Settings/replay_drafts.cpp` (`profile_replay_drafts.md`) | `src/features/profile/replay_drafts.c`; mkdir hook fixed in `bf2ed46`. | `written, untested` (never retested since the fix) |
| 26 | PC crash guards (`load_error_guard`, `mesh_unload_guard`, `unload_guard`, `texture_handle_limit`, `preset_lookup_guard`) | `Extension/World/*_guard.cpp` | Not ported: only if the same crash shows on console. | `N/A PS4` until a crash is reported |
| 27 | Graphics tiers and labels | `Rendering/graphics_labels.cpp`, `local_graphics_controls.cpp` | No graphics tier page on console. | `N/A PS4` |

Implemented but never reported on console (not gaps, listed so nobody reads them as done): Revert Boost (SKATER > CHEATS,
`revert_boost` off by default, `noclip.c`), Teleport to Freecam (button on SKATER > FREECAM, console `tp freecam`), speed
and air HUD, return-after-a-bail option `return_after_bail` (off by default; the ground-wipeout behaviour itself was
validated), bus stops per-stop list.

Not a gap, for the record: OrbiSkate has things ReSkate does not: screen capture to a Motion JPEG AVI in
`/data/OrbiSkate/replays` (`src/features/replay/video_export.c`), render scale, its own Go backend, a SQLite profile in
`/data/OrbiSkate/`, the challenge catalogue generated on PC (`pc/catalog/`), and the 60 fps note tied to Pooka's initfs
instead of a patch.

---

## 2. Online (phase 2)

Validated on console: account and console linking, sessions (browser, host, join, kick, close), UDP relay, other players'
skaters at 20 poses a second, their outfits, their boards and the 16 board bones, shared placed objects, nametags, the
PLAYERS card, the host's map followed by guests, spectating, player collision, and text chat with the session log.

### 2.1 Other players

| # | Missing | ReSkate source | OrbiSkate state | Test status |
|---|---|---|---|---|
| 28 | Remote skater sounds (rolling, landings, pushes) | `Multiplayer/Remote/native_audio*.cpp`, `audio_capture.h` | Not ported. Reverse started (`multiplayer_remote_audio.md`): why the PC submit does not port as-is. README: "Reverse engineering started". | `not started` (RE only) |
| 29 | Remote visual effects (grinds, dust, sparks) | `Multiplayer/Remote/native_vfx.cpp` | Not started. | `not started` |
| 30 | Lighter far-away players (puppet cost / throttled native evaluation) | `Multiplayer/Remote/puppet_cost.cpp` | No per-distance throttling in `pose_sync.c`; the game animates every skater it keeps. | `not started` |
| 31 | Player visibility distance | `multiplayer_menu.cpp` `multiplayer_display_settings` | No setting; every peer in the relay is spawned. | `not started` |
| 32 | Nametag extras: friend-only filter, gradients | `Hud/custom_nametags.cpp`, `Overlay/nametag_overlay.cpp`, `role_badge.h` | Done: name and distance, dots past 120 m (`nametag_dots`), HOST / CONTENT CREATOR / FRIEND badges, creator custom colour (`nametags.c`, `ui.cpp`). Missing: friend-only filter, gradients. | Basic labels `validated console`; dots and badges `written, untested` |

### 2.2 Chat and voice

| # | Missing | ReSkate source | OrbiSkate state | Test status |
|---|---|---|---|---|
| 34 | Emotes written as `:name:` | `Overlay/chat_emotes.cpp` | None. | `not started` |
| 35 | Bad-word filter on chat | `multiplayer_menu.cpp` display settings | None. The backend only filters names at registration (`moderation.go`). | `not started` |
| 36 | Chat bubbles above skaters, with distance / duration / history sliders | `multiplayer_menu.cpp` display settings | None. Chat only exists in the corner feed. | `not started` |
| 37 | Chat history beyond the corner feed | `chat_overlay.cpp` | `chat_history` plus scroll with L1+R1 in `overlay.c` ("Scrolled up, N newer"). | `written, untested` |
| 38 | Chat and session commands: `/help`, votes, admin | `Session/session_commands.cpp`, `Console/commands.cpp` | `/` opens a console command in a session (`chat.c`), so console commands run there. No `/help` list, no votes, no admin commands. | `partial`, `written, untested` |
| 39 | Proximity voice | `Multiplayer/Voice/voice_chat.cpp`, `native_voice.cpp` | `voice.c`: `sceAudioIn` 16 kHz, mixed by distance, push to talk, mic mute, talking indicator on the PLAYERS card. | `deprioritized` (user, 2026-11): `written, untested` (README: 🧪) |
| 40 | Voice settings: range, volumes, per-peer mute / volume | `multiplayer_session.cpp` (`LOBBY VOICE`, `HEARING`, `PLAYER VOLUMES`) | ONLINE > VOICE has them (range, volumes, per-peer mute and volume, PTT bind, mic mute). Capture device choice missing. | `deprioritized`; `written, untested` |
| 41 | Vote yes / no binds and votes | `skate_menu_settings.cpp` binds, `session_commands.cpp` | No votes and no binds. | `not started` |

### 2.3 Sessions and backend

OrbiSkate replaced ReSkate's Steam lobbies and dedicated server with its own process (`backend/`): accounts, pairing,
in-memory sessions, UDP relay, friends, invites, favorites, bans, join by code, a creator tag and an admin page. That is a
design choice; the table lists what exists in ReSkate's model and has no equivalent here.

| # | Missing | ReSkate source | OrbiSkate state | Test status |
|---|---|---|---|---|
| 42 | Join by code | `multiplayer_lobbies.cpp` `JOIN WITH A CODE` | Implemented: `draw_code_card`, `online_request_join_code`, backend join-by-code. | `written, untested` |
| 43 | Search a lobby by name | `multiplayer_lobby_search` | Filters (map, full, locked, favorites, my map) and sort exist; no text search, no ping column. | Browser `validated console`; individual filters `written, untested`; text search `not started` |
| 44 | Host options: pose rate (TPS), same-map only, visibility (public / friends) | `host_page` `LOBBY SETTINGS`, `WHO CAN JOIN` | Name, capacity, password, map = the host's current travel destination. | As shipped `validated console`; TPS / same-map / visibility `not started` |
| 45 | Map pool and rotation | `Session/session_view.cpp` MAP POOL, `server_map_update.cpp` | None: only "everyone follows the host's map" (`session_map.c`). | Host map `validated console`; pool `not started` |
| 46 | Dedicated servers (browser, no host console needed) | `Server/` (`server_engine.cpp`, `server_host.cpp`, `server_parks.cpp`) | No dedicated process: every session needs a hosting console (`backend/README.md`). | `not started` |
| 47 | Roles (admin / moderator) | `Server/ROLES.md`, `roles.h`, `developer_identity.cpp`, `special_page` | Only a "creator" tag (backend admin page, YOUR TAG card, nametag badge). No admin or moderator roles. | `partial`, `written, untested` |
| 48 | Bans: ban by id, ban on a server | `Server/global_bans.cpp`, `multiplayer_session.cpp` `BANS` | Ban from the host's player list (Square), BANS card with unban, backend ban / unban. | Kick `validated console`; bans `written, untested`; ban by id `not started` |
| 49 | Server / admin commands | `server_commands.cpp`, `SESSION` SERVER COMMAND card | None. | `not started` |
| 50 | Parties (invite, join, leave, promote) in lobbies and on servers | `Hud/native_party*.cpp`, `Session/party_book.cpp` | Not ReSkate's party model. A friends system exists instead: friends list, requests, INVITE, INVITES card, favorites (backend `/v1/friends`, `/v1/invites`). | Friends `written, untested`; parties `not started` |
| 51 | Co-op challenges | ReSkate multiplayer README | Study only (`coop_challenges_plan.md`); `coop_probe` logs only (`src/features/coop/net_probe.c`). | `not started` |
| 52 | Map download when joining a server on a custom map | `Assets/map_download.cpp`, `Overlay/map_download_card.cpp` | Phase 4. Nothing in the tree. | `not started` |
| 53 | Throwdowns with other players (wire, relay, lab, virtual players) | `Throwdowns/throwdown_wire.cpp`, `throwdown_relay.cpp`, `throwdown_lab.cpp`, `virtual_player_names.cpp` | Study only (`throwdowns_re_plan.md`, `throwdowns_net_design.md`, `throwdowns_solo_plan.md`); `throwdown_probe` logs only. The plugin-side reliable ordered datagram layer exists (`src/features/online/reliable.c`, host self-test) but no sender or handler uses it yet. | `not started` |
| 54 | Network distances / peer timing / ping / loss per peer in the menu | `multiplayer_session.cpp` NETWORK DISTANCES, `debug_page` PEERS | A 5 s rate line in the log; nothing in the menu. | `written, untested` (log only) |
| 55 | Reliable ordering and per-packet authentication on the relay | Steam networking or the dedicated server's transport | UDP relay only, unreliable and unordered, up to 1492 B, 60 s HMAC ticket, no per-packet crypto. | As designed; documented in `backend/README.md` |

---

## 3. The menu

The menu is Ex's ImGui overlay built into the plugin (`src/features/debug_ui/menu.cpp`). It follows ReSkate's pages,
names and subtitles. A greyed row comes from `not_yet(label, hint)` (shows `NOT YET`).

### 3.1 Pages and tabs that do not exist

| Missing | ReSkate source | Why |
|---|---|---|
| `PLUGINS` page (one page per installed plugin) | `plugins_page.cpp`, `plugin_overlay.cpp` | No plugin system on PS4. |
| `DEVELOPER` page | `skate_menu_settings.cpp` | ReSkate hides it too (`page_hidden`): not a real gap. The console lives in SETTINGS > CONSOLE. |
| ONLINE tab `PLAYERS AND CHAT` (bubble and filter settings) | `multiplayer_menu.cpp` | Items 35, 36 do not exist. ONLINE > VOICE, BANS and YOUR TAG do exist (inside SESSION and STATUS). |
| Dedicated servers in the ONLINE list | `join_page` SERVERS tab | No dedicated server (item 46). |
| Windowed menu with a mouse, full screen / window choice | `screen_page` MENU STYLE | OrbiSkate draws full screen only. |
| Message cards, plugin dialogs, map pictures, park previews | `message_card.cpp`, `plugin_dialog.cpp`, `menu_map_pictures.cpp`, `park_previews.cpp` | Features above do not exist (a PNG path hook for a future map icon exists in `ui.cpp`). |
| Mod manager page (load order, profiles, enable/disable) | `modding_menu.cpp`, `mod_manager_page.inl` | Phase 3. |

### 3.2 The `NOT YET` rows today (from `menu.cpp`, 2026-11-11)

| Page | Row | Why |
|---|---|---|
| MAP > TIME AND WEATHER > POST PROCESSING | Post processing (only while the post-process settings are not ready) | Otherwise film grain and vignette are real rows; chromatic aberration not located. |
| MAP > LAYERS AND CROWDS > POPULATION | Crowds | By design: EA turned moving cars and pedestrians off on PS4. |
| BUILD > PARK MODS | Park mods | Phase 3. |
| PROGRESS > MISSIONS | Start a mission | Needs `activateQuests` (`progression_mission_start.md`). |
| PROGRESS > CHALLENGES | Rewards | The catalogue carries no reward. |
| SANDBOX > TUNE | Presets and dials | Field names absent from the eboot (`skater_physics_tuning.md`). |
| MODS | Mods | Phase 3. |

Seven rows (was 23). Conditionally greyed rows that are not `NOT YET`: First person ("OFF IN CONFIG"), Noclip ("NO HOOK"),
No Bail and Hide game UI ("WAITING" until their hooks are ready), My map only ("Not on a travel map").

### 3.3 Content that exists but is thinner than ReSkate's

| Card | OrbiSkate today | ReSkate |
|---|---|---|
| PROGRESS > CHALLENGES | Game names (`rs_string_get`, validated 2026-11-01), search, type filter, hide completed, `done / total`. No reward. | Same, plus goal rows and rewards. |
| PROGRESS > BUS STOPS | `Unlock all`, map filter, per-stop list cycling Hidden / Locked / Unlocked (`written, untested`). | Same, plus the stop's map as a subtitle. |
| PROGRESS > PROFILE | District levels toggle, RIP score editable by keyboard. | Editable RIP score plus the rest of the progression profile. |
| ONLINE > PLAYERS | Names (`online_slot_name`), status, SPECTATE, talking indicator, per-peer voice controls. | Also host mark and badge on the row. |
| ONLINE > SESSIONS | Name, host, map, players, full / locked, map / favorites / my-map filters, sort, join code, invites. | Plus name search, ping, dedicated / server tags. |
| MODS | One `NOT YET` card. | The mod manager and the Thunderstore-installed list. |

### 3.4 The game's own pause menu

The three extra tabs (Multiplayer, Mod Options, Mod Manager) have their own pages, drawn by the overlay (`ui.cpp`, `ui_pause_tabs.md`),
validated on console (screenshots 2026-10-28 / 29). Their content is thin: Mod Manager shows "No mods found." and the custom
maps list "No custom maps found." (placeholders for phases 3 and 4); other tabs show "Not ported yet.". ReSkate's `NativeMenu/` hooks
the native party UI, which OrbiSkate does not.

---

## 4. Phases 3 and 4

- **Phase 3, mods: not started.** `pc/modmerge/` does not exist (`pc/` holds `catalog/` and `pkg/` only), no file
  redirection code in `src/`, the MODS page and BUILD > PARK MODS are `NOT YET`, the pause Mod Manager is a placeholder.
- **Phase 4, custom maps: not started.** Only the `ui.cpp` placeholder and a PNG path hook for a future map icon; no
  map download (item 52).

## 5. Cheapest next steps, by value

1. **Test the written-but-unreported features in one session**: join by code, friends and invites, bans, chat scroll,
   nametag badges, throwdown_offline lookup, speed HUD, Revert Boost, Teleport to Freecam, fog / sky / wind.
2. **Missions start** (item 16): one address (`activateQuests`), already documented.
3. **Remote skater sounds** (item 28): reverse already started, the most audible missing thing in a session.
4. **Lobby text search and host options** (items 43, 44): backend plus menu only, no game hook.
5. **Chat filter, emotes and bubbles** (items 35, 36, 34): plugin-side rendering only.
6. **Throwdowns in session** (item 53): large; the reliable layer is ready, nothing uses it yet.
7. **Phase 3** (`pc/modmerge/` and file redirection) unlocks park mods, mod manager, developer board and hoodie.

## 6. Where to look

| Area | Files |
|---|---|
| Menu pages and rows | `src/features/debug_ui/menu.cpp` (page enum at the top, one `draw_*_page` per page) |
| Online client | `src/features/online/online.c`, `chat.c`, `ime.c`, `reliable.c`; `backend/README.md` |
| Remote players | `src/features/multiplayer/` (`pose_sync.c`, `remote_board.c`, `remote_cosmetics.c`, `remote_collision.c`, `nametags.c`, `voice.c`, `spectate.c`) |
| Console | `src/features/console/console.c` |
| Offline profile | `notes/re/00_offline_inventory.md`, `src/features/profile/save_db*.c` |
| ReSkate references | `reference/ReSkate/Extension/UI/Overlay/skate_menu*.cpp` (pages), `Extension/Multiplayer/`, `Extension/Trainer/`, `Extension/Throwdowns/` |
| Plans | `notes/menu_not_yet_plan.md`, `throwdowns_*_plan.md`, `coop_challenges_plan.md`, `missions_challenges_offline_plan.md`, `customization_offline_plan.md` |
| Existing open items | `notes/re/00_triage_world_rendering_throwdowns.md`, `notes/re/00_port_130.md` (1.30 only) |

Keep this note current at each console report: flip a `written, untested` to `validated console` (or back), and delete rows
that get implemented rather than leaving them claiming a gap.
