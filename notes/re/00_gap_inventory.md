# Gap inventory: what OrbiSkate still lacks against ReSkate (2026-12-13)

Audit of 2026-12-13: the previous version (2026-11-11, `161efb2`) was re-checked against the 274 commits since then, the
code (`src/features/`, `src/modmerge/`, `src/features/debug_ui/menu.cpp`, `src/core/config.c`, `Launcher/src/`) and the
`validé console` lines of `notes/re/`. Rows that are now implemented were deleted; row numbers were kept so older
references still resolve (gaps in the numbering are deleted rows).

Comparison basis:

- `reference/ReSkate` at **`8515e16`** (main, 2026-11-18, after v2.1.4-5-hotfix-2), its `README.md` feature list, and the
  code under `Extension/` and `Engine/`.
- OrbiSkate tree at 2026-12-13 (HEAD `ce54823`), its [README](../../README.md), `src/features/`, `src/modmerge/`,
  `Launcher/`, `backend/` and the notes already in `notes/re/`.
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

Scope follows the project's own roadmap (`CLAUDE.md`): phase 1 offline, phase 2 online, phase 3 mods, phase 4 maps. Since
2026-11-21 phases 2 to 4 move forward side by side. A gap below is not automatically a bug: the plugin deliberately ships
what works on console first.

Done and removed from the gap lists (validated console unless noted): rotating parks (`park_randomize`, 2026-11-01), world
layers, replay keyframe smoothing (2026-11-01), Hide HUD, the developer console and its commands (2026-11-04), text chat and
session log, teleport and return after a bail (`skater_teleport.md`), film grain and vignette (2026-10-31), challenge names
(`progression_string_get.md`, 2026-11-01), freecam and noclip binds (2026-11-04). New since 2026-11-11: stretched resolution
(`render_stretch.md`, 2026-11-12), trick names missing from the string table fixed in the game's ticker
(`progression_string_get.md`, 2026-11-12), the `/mods` mount and texture mods (2026-11-20 to 22, section 4), custom maps that
load and play (Mirage 2026-11-26, Skate3Improved 2026-11-28, section 4).

Not a gap: **population** (pedestrians and traffic) having no visible effect is expected on PS4 (EA turned moving cars and
pedestrians off; `world_population.md`). The `Crowds` row stays greyed by design.

---

## 1. Offline (phase 1)

Phase 1 works on console: offline boot, local profile, hub tiles, quests, neighborhoods, challenges, cosmetics and
loadouts, board wear, news, RIP card, bus stops, placed objects restored after a restart. What remains is **content or
comfort ReSkate has and OrbiSkate does not**.

| # | Missing | ReSkate source | OrbiSkate state | Test status |
|---|---|---|---|---|
| 1 | Throwdowns: plugin modes (custom rules, kit) on top of the offline catalogue | `Extension/Throwdowns/native_throwdowns.cpp`, `skate_trick_rule.cpp`, `custom_modes.cpp`, `throwdown_kit.cpp` | `throwdown_offline` (config 1) answers the catalogue, "others allowed" and the UI player lookup (`src/features/throwdowns/`); mode switches in `engine_settings.c`. No custom modes. | Catalogue and host lookup `written, untested`; custom modes `not started` |
| 2 | Trainer: physics dials and presets, trick speeds, off-board values | `Extension/Trainer/` (`trainer_page.cpp`, `trainer_presets.cpp`) | Game speed, score HUD, speed HUD, jump readout in MAP & HUD (`647e705`), saved spot + GO THERE, return after a bail, console `tp`. SANDBOX > TUNE "Presets and dials" is a greyed row: the tuning asset layout matches PC but the field names are absent from the eboot (`skater_physics_tuning.md`). | Teleport and return after a bail `validated console`; game speed, HUDs, jump readout `written, untested`; dials and presets `not started` |
| 4 | Pause-map waypoint | `Trainer/trainer_waypoint.*` | Per-map practice markers exist (5 slots, `markers.txt`, `647e705`). The pause-map waypoint needs the map POI manager, `model_record`, `model_type` and the POI layout, none located (`skater_trainer_port.md`). | Markers `written, untested`; waypoint `not started` |
| 7 | Music through the game's own music player, Spotify / YouTube / Plex | `Extension/Music/`, `SpotifyHelper/` | Local `.ogg` / `.wav` player on its own audio port (`music.c`, config `music` 0), native music screen offline (`music_ui.c`, config `music_ui` 1), playlists declared by mods (`reskate-music.json`) with covers. Spotify: the PS4 app and the system music service were studied (`music_spotify_ps4_app.md`, `music_ps4_service.md`); route C is dead (the game process cannot open IPMI to `SceMusicCoreServer`, `ce54823`), next lead is the Web API. | `partial`, `written, untested`; Spotify `not started` (RE only) |
| 8 | Park Editor: native move | `Extension/UI/Overlay/park_editor*.cpp` | BUILD > PARK EDITOR: select, move, turn, snap, copy, delete, undo (`park_editor.c`); named sets persisted and select at view (`5694723`). Native move is blocked (`objects_park_editor.md`). | SAVE SET / PLACE SET `validated console` (2026-11-04, in-memory version); named persisted sets and view pick `written, untested`; native move `not started` |
| 9 | Park mods (parks made by others), loaded from the mod layer | `park_previews.cpp`, `Assets/mod_layers.cpp` | BUILD > PARK MODS greyed `NOT YET`. The mod pipeline now exists (section 4); nothing reads a park from it. | `not started` |
| 10 | Saved objects browser: search, teleport, clear all | `skate_menu_world.cpp` `saved_objects` | Browser with PLACE AGAIN and DELETE exists. | Restore path `validated console` (2026-10-24); browser `written, untested` |
| 14 | Atmosphere: ReSkate's generic per-property rows | `World/local_atmosphere_controls.cpp`, `visual_environment.cpp`, `atmosphere_menu.cpp` | Fog (`fog`, off), sky and wind multipliers (`atmosphere`, on), the remaining Sky and Wind fields and chromatic aberration (Filmic component, `probable`, `5d39afb`, `world_filmic.md`); film grain and vignette. | Film grain, vignette `validated console` (2026-10-31); fog, sky, wind, chromatic aberration `written, untested` |
| 16 | Missions: start / replay a mission | `progression_menu.cpp` `missions` | PROGRESS > MISSIONS lists missions (group, search, Done / Not done, `written, untested`). "Start a mission" is greyed `NOT YET`: needs `activateQuests` (`progression_mission_start.md`). | List `written, untested`; start `not started` |
| 18 | Binds for the remaining plugin actions | `skate_menu_settings.cpp` `binds_page` | Present: push to talk, voice mute, nametags, nametag dots, freecam, noclip, and since `0649c39` hide HUD, challenges, time of day, first person, no bail, forward and up boosts. Missing: freecam controller, teleport to freecam, off-board up, vote yes / no. | Freecam, noclip binds `validated console` (2026-11-04); the `0649c39` binds `written, untested`; the rest `not started` |
| 20 | Developer board and hoodie | `Customization/developer_board.cpp`, `developer_hoodie.cpp` | Not ported. No longer blocked: the mod merge exists (section 4). The item browser itself exists (SKATER > OUTFIT > ITEM BROWSER, origins GAME / STORE). | Browser `written, untested`; board and hoodie `not started` |
| 21 | Build Kit limits and labels (name fallbacks in the Object Browser) | `objects_buildkit_limits.md`; ReSkate `local_buildkit_*` | Not ported; only `setting_enable_old_buildkit_object_browser` exists. Category tabs got thumbnails and readable `bk*` titles (`2ddb3a9`, `374f91c`). | Tabs `written, untested`; limits `not started` |
| 22 | Breadcrumbs trail (user value type 6) | not a ReSkate feature (PS4-specific game value) | Reversed (`probable`, `00_offline_inventory.md`), not ported: visual only, needs an Any serializer. | `not started` on purpose |
| 23 | Gameplay settings ECS hooks (`gameplay_get/set_*`, `get_bool/set_bool`) | `Extension/Settings/` | Not needed: the save services already persist the values. | Settings survive a restart: `validated console` (2026-10-21, 2026-10-29) |
| 24 | Plugin-provided content (grind exit triggers, Board Break, Road Rash, FPV drone, custom throwdown modes) | `Extension/Plugins/`, `contrib/throwdown-kit.md` | A Luau plugin host now runs the `reskate-plugin.json` mods (`src/features/plugins/`, `3e5c6af`): every ReSkate API name and the manifest rules exist; camera, HUD, audio, skater, time, toast, console, chat, session, files, storage and package are bound, the rest returns nil and says so once (`api_stubs.cpp`). Config `plugins` 0: the first boot with it on crashed in `plugins_tick` (2026-11-22); a `plugins_tick` crash was fixed in `e4cf3e1` (2026-12-10). Samples: `notes/plugin_samples/` (camera, HUD, audio). | Host `written, untested` (no report of a plugin running); the ReSkate plugins themselves not checked one by one |
| 25 | Replay drafts | `Extension/Settings/replay_drafts.cpp` (`profile_replay_drafts.md`) | `src/features/profile/replay_drafts.c`; mkdir hook fixed in `bf2ed46`. | `written, untested` (never retested since the fix) |
| 26 | PC crash guards (`load_error_guard`, `mesh_unload_guard`, `unload_guard`, `texture_handle_limit`, `preset_lookup_guard`) | `Extension/World/*_guard.cpp` | Not ported as such. Custom maps brought their own PS4 guards (`rc2_null_guard`, `rc2_stream_guard`, `render_null_sub`, `chunk_guid_guard`, section 4). | `N/A PS4` until the same crash is reported |
| 27 | Graphics tiers and labels | `Rendering/graphics_labels.cpp`, `local_graphics_controls.cpp` | No graphics tier page on console. | `N/A PS4` |

Implemented but never reported on console (not gaps, listed so nobody reads them as done): Revert Boost (SKATER > CHEATS,
`revert_boost` off by default, `noclip.c`), Teleport to Freecam (button on SKATER > FREECAM, console `tp freecam`), speed
and air HUD, return-after-a-bail option `return_after_bail` (off by default; the ground-wipeout behaviour itself was
validated), bus stops per-stop list, first person R3 toggle on foot (`f9c6000`) and console `firstperson`, hiding skate.'s
bottom-left HUD (`hud_corner`, `65d75e2`), HUD, nametags and chat hidden while the pause menu is open (`8152be0`).

Not a gap, for the record: OrbiSkate has things ReSkate does not: screen capture to a Motion JPEG AVI in
`/data/OrbiSkate/replays` (`src/features/replay/video_export.c`), render scale, its own Go backend, a SQLite profile in
`/data/OrbiSkate/`, the challenge catalogue generated on PC (`pc/catalog/`), the 60 fps note tied to Pooka's initfs
instead of a patch, and the OrbiSkate Launcher homebrew pkg (`ORBI00001`, shipped with each release since 0.1.9).

---

## 2. Online (phase 2)

Validated on console: account and console linking, sessions (browser, host, join, kick, close), UDP relay, other players'
skaters at 20 poses a second, their outfits, their boards and the 16 board bones, shared placed objects, nametags, the
PLAYERS card, the host's map followed by guests, spectating, player collision, and text chat with the session log.

New since 2026-11-11, `written, untested`: mods follow the session (`mp_host_mods` 1, `session_mods.c`): the host
publishes its enabled mods, a guest installs the missing ones from the catalog and merges them live. A custom map is
refused in a session (`a6366fb`).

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
| 34 | Emotes written as `:name:` | `Overlay/chat_emotes.cpp` | None. Scoped in `notes/emotes_plan.md` (plugin-side rendering only). | `not started` |
| 35 | Bad-word filter on chat | `multiplayer_menu.cpp` display settings | None. The backend only filters names at registration (`moderation.go`). | `not started` |
| 36 | Chat bubbles above skaters, with distance / duration / history sliders | `multiplayer_menu.cpp` display settings | None. Chat only exists in the corner feed. | `not started` |
| 37 | Chat history beyond the corner feed | `chat_overlay.cpp` | `chat_history` plus scroll with L1+R1 in `overlay.c` ("Scrolled up, N newer"). | `written, untested` |
| 38 | Chat and session commands: `/help`, votes, admin | `Session/session_commands.cpp`, `Console/commands.cpp` | `/` opens a console command in a session (`chat.c`), so console commands run there. No `/help` list, no votes, no admin commands. | `partial`, `written, untested` |
| 39 | Proximity voice | `Multiplayer/Voice/voice_chat.cpp`, `native_voice.cpp` | `voice.c`: `sceAudioIn` 16 kHz, mixed by distance, push to talk, mic mute, talking indicator on the PLAYERS card. | `deprioritized` (user, 2026-11): `written, untested` (README: 🧪) |
| 40 | Voice settings: range, volumes, per-peer mute / volume | `multiplayer_session.cpp` (`LOBBY VOICE`, `HEARING`, `PLAYER VOLUMES`) | ONLINE > VOICE has them (range, volumes, per-peer mute and volume, PTT bind, mic mute). Capture device choice missing. | `deprioritized`; `written, untested` |
| 41 | Vote yes / no binds and votes | `skate_menu_settings.cpp` binds, `session_commands.cpp` | No votes and no binds. | `not started` |

### 2.3 Sessions and backend

OrbiSkate replaced ReSkate's Steam lobbies and dedicated server with its own process (`backend/`): accounts, pairing,
in-memory sessions, UDP relay, friends, invites, favorites, bans, join by code, a creator tag, the host's mods and an admin
page. That is a design choice; the table lists what exists in ReSkate's model and has no equivalent here.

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
| 52 | Custom maps in a session and map download when joining | `Assets/map_download.cpp`, `Overlay/map_download_card.cpp` | Custom maps load solo (section 4), but a session refuses them (`a6366fb`). No map download. The host's mods do follow the session (`mp_host_mods`). | `not started` |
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
| `PLUGINS` page (one page per installed plugin) | `plugins_page.cpp`, `plugin_overlay.cpp` | The plugin host exists (row 24, off by default), but no page lists plugins or draws their UI. |
| `DEVELOPER` page | `skate_menu_settings.cpp` | ReSkate hides it too (`page_hidden`): not a real gap. The console lives in SETTINGS > CONSOLE. |
| ONLINE tab `PLAYERS AND CHAT` (bubble and filter settings) | `multiplayer_menu.cpp` | Items 35, 36 do not exist. ONLINE > VOICE, BANS and YOUR TAG do exist (inside SESSION and STATUS). |
| Dedicated servers in the ONLINE list | `join_page` SERVERS tab | No dedicated server (item 46). |
| Windowed menu with a mouse, full screen / window choice | `screen_page` MENU STYLE | OrbiSkate draws full screen only. |
| Message cards, plugin dialogs, park previews | `message_card.cpp`, `plugin_dialog.cpp`, `park_previews.cpp` | Features above do not exist. Map pictures exist for custom maps only: a tile shows the mod's `icon.png` or its loading-screen picture (`294ded6`, `8234b89`). |

The mod manager page that was in this table now exists: see MODS in 3.3.

### 3.2 The `NOT YET` rows today (from `menu.cpp`, 2026-12-13)

| Page | Row | Why |
|---|---|---|
| MAP > LAYERS AND CROWDS > POPULATION | Crowds | By design: EA turned moving cars and pedestrians off on PS4. |
| BUILD > PARK MODS | Park mods | Item 9. |
| PROGRESS > MISSIONS | Start a mission | Needs `activateQuests` (`progression_mission_start.md`). |
| PROGRESS > CHALLENGES | Rewards | The catalogue carries no reward. |
| SANDBOX > TUNE | Presets and dials | Field names absent from the eboot (`skater_physics_tuning.md`). |

Five rows (was 7, then 23). The MODS row is gone. Conditional `NOT YET` rows, greyed only when a hook is off or missing:
post processing rows (until the game's post-process settings are ready), Chromatic aberration (`filmic=0` or Filmic not
hooked), Aspect ratio (`stretch_hooks=0` or not hooked). Other conditionally greyed rows: First person ("OFF IN CONFIG"),
Noclip ("NO HOOK"), No Bail and Hide game UI ("WAITING" until their hooks are ready), My map only ("Not on a travel map").

### 3.3 Content that exists but is thinner than ReSkate's

| Card | OrbiSkate today | ReSkate |
|---|---|---|
| PROGRESS > CHALLENGES | Game names (`rs_string_get`, validated 2026-11-01), search, type filter, hide completed, `done / total`. No reward. | Same, plus goal rows and rewards. |
| PROGRESS > BUS STOPS | `Unlock all`, map filter, per-stop list cycling Hidden / Locked / Unlocked (`written, untested`). | Same, plus the stop's map as a subtitle. |
| PROGRESS > PROFILE | District levels toggle, RIP score editable by keyboard. | Editable RIP score plus the rest of the progression profile. |
| ONLINE > PLAYERS | Names (`online_slot_name`), status, SPECTATE, talking indicator, per-peer voice controls. | Also host mark and badge on the row. |
| ONLINE > SESSIONS | Name, host, map, players, full / locked, map / favorites / my-map filters, sort, join code, invites. | Plus name search, ping, dedicated / server tags. |
| MODS | INSTALLED and GET MODS tabs: installed mods, load order, APPLY (live merge, `mods_live` 1), catalog page with a search, install (`5ccb5b8`, `9351a4f`, `efc388a`). Merge toast at the bottom right. `written, untested`. | Plus mod profiles, variants choice and the Thunderstore store shelves (the launcher has profiles and variants, section 4). |

### 3.4 The game's own pause menu

The three extra tabs (Multiplayer, Mod Options, Mod Manager) have their own pages, drawn by the overlay (`ui.cpp`,
`ui_pause_tabs.md`), validated on console (screenshots 2026-10-28 / 29). The custom maps list now shows the mods' custom
maps with their picture and travels to them (`092ad0c`). The Mod Manager tab is still a static "No mods found." page;
other tabs show "Not ported yet.". ReSkate's `NativeMenu/` hooks the native party UI, which OrbiSkate does not.

---

## 4. Phases 3 and 4

The merge runs in the plugin (`src/modmerge/`, C++20 with exceptions, port of ReSkate's `Engine/Vfs` and
`Engine/Resource`), decodes the game's data with the eboot's Oodle and writes uncompressed CAS blocks into
`/data/OrbiSkate/mods/patch/`, mounted as VFS `/mods`. The launcher downloads and arranges the mods. There is no
`pc/modmerge/`: that plan was dropped for the in-plugin merge.

### 4.1 Phase 3, mods

Validated console:
- `/mods` mount of `/data/OrbiSkate/mods`, read as the Patch layer (`4738c50`, 2026-11-20, `mods_vfs_mounts.md`,
  `mods_layer_prefix.md`).
- The C++ toolchain, heap and exceptions in the plugin (2026-11-21/22, `mods_toolchain_cpp.md`).
- CAS decode with the game's Oodle (2026-11-21, `assets_oodle_decompress.md`).
- Texture mods: `smokeysweater` (BC7, 2-slice array) shows correctly in the clothes menu (2026-11-22, `99f4786`,
  `mods_pc_ps4_compat.md`, `mods_patch_payloads.md`). The merge took 14 s and wrote 219 MiB; the merge heap read 65484 KiB
  of its 64 MiB: check the headroom before adding more mods.

| # | Missing or unconfirmed | ReSkate source | OrbiSkate state | Test status |
|---|---|---|---|---|
| 56 | Live merge from the menu (APPLY without a restart) | `Engine/Vfs/` live reload | `src/modmerge/live.cpp`, `mods_live` 1 (`mods_live_merge.md`: nothing validated). | `written, untested` |
| 57 | Music mods that play | `Extension/Music/` | Merged again with their sound wave resources (`0xB2C465F6` as is), covers shown through `vfs:` links. A mod song was **silent** on console (2026-11-24, `mods_music.md`). | `partial`: silent |
| 58 | Emote (gesture) mods | `EmotePacker/`, `Customization/` item browser | Animation clips and music snapshots taken as they are (`2026-12-10`). Gesture pipeline studied in `notes/emotes_plan.md`. | `written, untested` |
| 59 | Mod variants and modpacks | launcher, `mod_store_view.cpp` | Launcher: modpacks with dependencies, `brought-in.json`, variants (`reskate-plugin.json` "variants", `variants.json`, `8e6a96e`); the merge loads each mod's chosen variant first (`notes/modpacks_plan.md`). Not ported: the store's unshelved categories. | `written, untested` |
| 60 | Mod content that needs more than a file swap: park mods (#9), developer board and hoodie (#20), plugins (#24) | see those rows | See those rows. | `not started` / `written, untested` |

### 4.2 Phase 4, custom maps

Validated console:
- Travel to a mod's custom map from the CUSTOM MAPS row, by its manifest name and start point (`092ad0c`, `eb5c1b2`;
  used by every test below).
- Bedroom: NULL bindless descriptor guarded (`rc2_null_guard`, 2026-11-25, `mods_custom_map_shaders.md`).
- Mirage: loads and plays at 30 fps with `rc2_stream_guard` (2026-11-26, `render_rc2_vertex_streams.md`). Root cause
  (which merged shader state binds the 5-stream mesh to the offending program) still open.
- Skate3Improved: the load-time hang is fixed by the emitter-graph substitute (2026-11-26, `hang_watchdog.md`); the render
  crash is guarded; with `chunk_guid_guard` the map loads and plays (2026-11-28, `render_chunk_guid_lookup.md`).

| # | Missing or broken | OrbiSkate state | Test status |
|---|---|---|---|
| 61 | In-gameplay hang on Skate3Improved | After ~17 min, on a `time_of_day` lighting layer change; the suspect thread varies (GameSimulationLoop, Job0). `hang_probe` is ready to name the wait site, off by default (`set hang_probe 1`). | Hang `validated console` (2026-11-27); cause `not started` |
| 62 | Chunk `614dd771` missing on Skate3Improved (yellow placeholder block on the skater) | Owner found (type `957C32B1`, AtlasTexture `probable`); the merge now keeps the atlas texture's chunk (2026-12-10). | Fix `written, untested` |
| 63 | Rolling sound on some maps | Per-map ground data: bedroom works, Mirage is silent (`125d843`, `audio_surface_roll_sound.md`). | `not started` |
| 64 | Bo2 crash | Expression VM crash, game-side (`125d843`, `expr_property_resolve_crash.md`). | `not started` |
| 65 | Custom maps in a session, map download | See #52. | `not started` |

---

## 5. Cheapest next steps, by value

1. **Test the written-but-unreported features in one session**: the 2026-11-11 batch (practice markers, jump readout,
   named park sets and view pick, the new binds, chromatic aberration and Sky / Wind fields), the MODS page and APPLY
   (#56), `mp_host_mods`, join by code, friends and invites, bans, chat scroll, nametag badges, throwdown_offline lookup.
2. **Skate3Improved**: test the chunk `614dd771` fix (#62), then arm `hang_probe` for the in-gameplay hang (#61).
3. **Plugins**: turn `plugins` on with the `e4cf3e1` fix and run `notes/plugin_samples/` (#24).
4. **Music mods silent** (#57): the log and klog while a mod song should play (`mods_music.md`, "To fetch").
5. **Missions start** (item 16): one address (`activateQuests`), already documented.
6. **Remote skater sounds** (item 28): reverse already started, the most audible missing thing in a session.
7. **Lobby text search and host options** (items 43, 44): backend plus menu only, no game hook.
8. **Chat filter, emotes and bubbles** (items 35, 36, 34): plugin-side rendering only.
9. **Custom maps in a session** (#52) and **throwdowns in session** (item 53): large.

## 6. Where to look

| Area | Files |
|---|---|
| Menu pages and rows | `src/features/debug_ui/menu.cpp` (page enum at the top, one `draw_*_page` per page) |
| Online client | `src/features/online/online.c`, `chat.c`, `ime.c`, `reliable.c`, `session_mods.c`; `backend/README.md` |
| Remote players | `src/features/multiplayer/` (`pose_sync.c`, `remote_board.c`, `remote_cosmetics.c`, `remote_collision.c`, `nametags.c`, `voice.c`, `spectate.c`) |
| Mods | `src/modmerge/` (merge), `src/features/mods/` (layer, mount), `Launcher/src/` (`mods.cpp`, `mod_manager.cpp`), `notes/re/mods_*.md` |
| Custom maps | `src/features/render/` (guards), `src/core/crash.c` (`hang_probe`), `notes/re/hang_watchdog.md`, `render_*.md`, `mods_custom_map_*.md` |
| Plugins | `src/features/plugins/` (`api_*.cpp`, `api_stubs.cpp`), `notes/plugin_samples/` |
| Console | `src/features/console/console.c` |
| Offline profile | `notes/re/00_offline_inventory.md`, `src/features/profile/save_db*.c` |
| ReSkate references | `reference/ReSkate/Extension/UI/Overlay/skate_menu*.cpp` (pages), `Extension/Multiplayer/`, `Extension/Trainer/`, `Extension/Throwdowns/`, `Extension/Plugins/`, `Engine/Vfs/` |
| Plans | `notes/menu_not_yet_plan.md`, `throwdowns_*_plan.md`, `coop_challenges_plan.md`, `missions_challenges_offline_plan.md`, `customization_offline_plan.md`, `modpacks_plan.md`, `emotes_plan.md` |
| Existing open items | `notes/re/00_triage_world_rendering_throwdowns.md`, `notes/re/00_port_130.md` (1.30 only) |

Keep this note current at each console report: flip a `written, untested` to `validated console` (or back), and delete rows
that get implemented rather than leaving them claiming a gap.
