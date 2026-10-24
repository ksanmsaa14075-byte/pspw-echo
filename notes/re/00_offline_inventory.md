# Offline mode inventory (phase 1)

Source: `reference/ReSkate` at `v1.1.3` (commit `2cdc5ee`), re-checked against **v2.0.2** (commit `8452f88`, PR #4) on 2026-10-10:
still a single `Engine/Game/Build/20260929` (only added/extended headers, no removed or changed entry), `supported_build.h` unchanged, and
`offline_boot.cpp`, `menu_entry_hook.cpp`, `menu_entry.h`, `progression_service_guard.cpp`, `entitlement_request_hook.cpp`, `level_requests.cpp` unchanged.
`client_tick.cpp` and `runtime_init.cpp` changed only for features unrelated to these notes. The `addr::` correspondences in `notes/re/` stay valid.
New in v2.0.2: `Extension/Boot/ea_service_block.cpp` (see `runtime_ea_service_block.md`).

Address headers: `Engine/Game/Build/20260929/` (`addr = game::build::v20260929`, Steam build `25414733`,
probably PC patch 0.32.2 of 2026-09-29). PS4 is 1.25 (July 2026): functions may differ between the two.
A local PC `Skate.exe` with the exact supported SHA-256 is used read-only for PC disassembly. PC values are RVAs
in `Skate.exe` (Windows x64, MSVC). They are **not** valid on PS4.

PS4 eboot facts used below: Ghidra image base `0x1000000` = ELF text vaddr 0 (file offset `0x4000`).
Clang, System V. Typical prologue `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` appears
**25 470 times** in text, so a 16-byte prefix is never a unique signature on PS4. Use ≥ 32 bytes.

## Activation order on PC (`Runtime/runtime_init.cpp`, lines 223–290)

1. `prepare_progression_service_guard` (forwarding only)
2. `start_offline_boot` (OnlineEnabled hook; refuses if `engine::backend_services` is already non-null)
3. `arm_progression_service_guard`
4. `initialize_local_profile` (≈ 60 hooks + contracts, JSON store)
5. `start_menu_entry` (session-failure menu)
6. fixed-stop entitlement provider + entitlement request trace (CheckUsersEntitlements)
7. neighborhood unlock, named/gameplay settings, skater slots, main mission override, etc.

## Inventory, by priority

P0 = blocks boot or entering the world. P1 = needed for the profile/progression to be saved locally.
P2 = comfort/content. N/A = PC only, nothing to port.

| # | Prio | Feature | ReSkate file / function | `addr::` entries (PC RVA) | What the hook does | Stable clues for PS4 |
|---|---|---|---|---|---|---|
| 1 | P0 | Global offline: "online enabled" predicate | `Extension/Boot/offline_boot.cpp` — `start_offline_boot`, `online_enabled_function_hook` | `global_offline::online_enabled` (0x3b8830, body `b0 01 c3` + int3), `backend_predicate_return` (0x2830c4), `async_prepare_character_return` (0x7fe2f2), `character_readiness_return` (0x8070d5), `flow_adapter_return` (0x58e2abe), `post_spawn_progression_return` (0x82ab99); `engine::backend_services` (0x71e17e0) | Detour on the shared leaf. Forces **false** only for 5 exact caller return addresses (the Flow one only until the local object browser is ready; post-spawn only until local profile events are active). Must be installed before the backend singleton exists. | Leaf is a constant `return true`. Character-readiness caller is the function right after `entitlements_ready` (`movzx eax, byte [rcx+0x220]; ret`) and starts with a system lookup by hash `0xbf0f9789`. Flow callable `getIsOnlineEnabled` is selected by GUID: **no string on PS4**. See `global_offline_online_enabled.md`. |
| 2 | P0 | Progression service null guard | `Extension/Progression/progression_service_guard.cpp` — `prepare_/arm_progression_service_guard`, `progression_dispatch_hook` | `progression_service_guard::dispatch` (0x329f30), `progression_call` (0x85858f), `progression_caller_return` (0x8585a0) | Skips the progression event dispatch when the looked-up service is null **and** the caller is the play-event send path (inside `profile::send_contract`). Everything else forwards. | `"Failed to get progression service"`, `"sendImmediatePlayEvent called with empty eventId"`, `dingo.services.progression.game.v1.SendPlayEvent(s)Request`. See `progression_service_guard.md`. |
| 3 | P0 | Entitlement check (CheckUsersEntitlements) | `Extension/Progression/entitlement_request_hook.cpp` (trace, owns the detour) + `fixed_stop_entitlement_provider.cpp` | `engine::check_entitlements` = `entitlement_trace::check_entitlements` (0x774340), `entitlement_trace::request_builder` (0x3912d0), `result_reducer` (0x76d900), `continuation_callback` (0x76f7f0), `entry_builder_call/return`, `callback_reducer_call/return`; `fixed_stop_entitlement::*` (group enumeration 0x77458f, promise completion, result vector…) | Detour on the entry. When every requested ID is a locally owned fixed stop, it completes the promise locally with "owned" and writes a null future. Otherwise it forwards (would hit the server). | `"No Client Game Manager"`, `"No current game group"`, `"No DingoAmpProgression"`, `dingo.services.progression.game.v1.CheckUsersEntitlementsRequest`, `"Missing entitlements in request"`, `"Error occurred checking users entitlements. Response is null."`. See `progression_check_entitlements.md`. |
| 4 | P0 | Local profile: play-event history (load / ready / send) | `Extension/Profile/local_profile_runtime.cpp` — `initialize_local_profile`, `load_events_hook`, `ready_hook`, `send_event_hook` | `profile::load_contract` (0x855140), `ready_contract` (0x856af0), `send_contract` (0x858250), `cache_contract` (0x857310), `complete_load_contract` (0x84ec40), `success_contract` (0x84cf30), `refresh_graph_contract`, `play_event_manager_vtable` | `load`: hydrates the native manager from the JSON profile. `ready`: returns true once hydrated (`manager+0xb8 == 1`). `send`: stores the event locally instead of sending it. | Play-event strings: `"getPlayEvents response missing for eventId: "`, `"Error occurred getting PlayEvent data. Response is null."`, `"PlayEventSendDelayMs"` (EBX field), `/dingo.services.progression.game.v1.Progression/getPlayEvents`. |
| 5 | P0 | Local entitlement ownership | `local_profile_runtime.cpp` — `has_entitlement_hook`, `entitlements_ready_hook` | `profile::has_entitlement_contract` (0x806f10), `entitlements_ready_contract` (0x807090) | `entitlements_ready` → true once the local profile is active. `has_entitlement` → answers from the saved profile, otherwise native lookup. | PC `entitlements_ready` = byte getter at `manager+0x220` (offset to re-check on PS4). The next function uses hash `0xbf0f9789`. |
| 6 | P0 | Session-join failure on the splash menu | `Runtime/menu_entry_hook.cpp` — `menu_expression`; `Engine/Game/UI/menu_entry.h` | `runtime::menu_expression` (0x2d39900) | Hooks the menu expression evaluator. When the graph is `Flow_Splash/…_OnBegin` that shows `ID_SESSION_JOIN_FAIL` (matched by bytecode header), queues the local menu instead of the error. | Bytecode header bytes in `menu_entry.h` (`47 88 a0 59 ff ff ff ff 08 00 00 00 …`): data, platform-neutral if the RES format is the same. String `ID_SESSION_JOIN_FAIL` **not found** in PS4 eboot (it lives in game data). |
| 7 | P0 | Starter profile and onboarding | `local_profile_runtime.cpp` (`register_onboarding_hook`), `Extension/Profile/profile_defaults.cpp` | `profile::register_onboarding_contract` (0x82a0c0), `apply_onboarding_contract`, `onboarding_accessor_contract`, `onboarding_system_offset`, `starter_profile_contract` (0x5306b0) | Registers/applies onboarding state from the local profile and builds the starter skater. | Onboarding IDs in `local_profile.h` (`Ent_Intro_Q01_Set`, `GoToCity`…), EBX names `OnboardingSets`, `OnboardingSetId`, `EnableOnboardingPersistence`, `"Active OnboardingSet"`. |
| 8 | P1 | Online / session trigger readiness | `Extension/Progression/local_entitlement_trigger_runtime.cpp` — `trigger_online_hook`, `trigger_session_hook` | `profile::trigger_online_contract` (0x849e70), `trigger_session_contract` (0x86cd60) | Returns true when a local trigger (or a native throwdown) is ready, else native. | To find via callers of the entitlement manager. |
| 9 | P1 | User values / gameplay settings / native settings | `local_profile_runtime.cpp`, `Extension/Settings/*` | `profile::user_get_*/user_set_*` (0x3f1e80…), `gameplay_get_*/set_*` (0x804f60…), `native_setting_get/set`, `get_bool/set_bool` (0x86b1c0 / 0x875890) | Reads/writes go to the local profile instead of the backend user-value service. | Typed getter/setter families. Success/error callbacks. |
| 10 | P1 | Cosmetics, loadout, catalog | `Extension/Customization/*`, `local_profile_runtime.cpp` (`load_cosmetic_hook`, `save_cosmetic_hook`) | `profile::load_cosmetic_contract`, `save_cosmetic_contract`, `cosmetic_*`; `native_cosmetics.h`, `local_cosmetic_catalog.h` | Loadout saved locally. Catalog built from the content cache. | EBX type names, cosmetic slot type. |
| 11 | P1 | Progression: missions, neighborhoods, challenges, rip score, bus stops | `Extension/Progression/*` (`mission_progression_override`, `neighborhood_unlock_override`, `local_challenge_runtime`, `local_rip_score_runtime`, `fast_travel_unlock`) | `mission_progression.h`, `neighborhood_unlock.h`, `local_challenge.h`, `local_rip_score.h`, `local_neighborhood.h`, `profile::challenge_*` | Local evaluation and storage of progress normally computed by the server. | `neighbourhood_rank_*` IDs, challenge strings. |
| 12 | P2 | News (MOTD) | `local_profile_runtime.cpp` (`news_first_hook`, `news_list_hook`, `news_subscribe_hook`) | `profile::news_*` | Local/empty news instead of server MOTD. | `MotdMessage`, `MotdData`. |
| 13 | P2 | Player card | `local_profile_runtime.cpp` (`local_player_info_hook`) | `profile::card_*`, `local_player_card.h` | Local player card info. | — |
| 14 | P2 | Objects / placements, location travel | `Extension/Objects/*`, `Extension/Travel/*` | `profile::object_*`, `placement_*`, `location_travel.h`, `local_location_travel.h` | Local object categories and teleports. | — |
| 15 | P2 | Content cache (catalogue chunks, CDN images) | `Extension/Profile/local_profile.cpp` (`content_cache::catalogs()`) | — (no address: a file cache installed by the launcher, `ReSkateCache` release `25414733.zip`) | Provides item names, challenges, default entitlements offline. | Data, not code. Must be produced for the **PS4** build: format and contents not checked. |
| — | N/A | Anti-tamper startup frame | `Extension/Boot/startup_interventions.cpp` | `startup_interventions::*` | PC protection VM workaround. | PC only. |
| — | N/A | Steam offline / restart guard, EA app block, user-data redirect | `Extension/Boot/offline_steam.cpp`, `steam_restart_guard.cpp`, `ea_app_block.cpp`, `user_data_redirect.cpp` | — (Win32 / Steam imports) | Stand-in Steam interfaces, blocks EA app, moves `%LOCALAPPDATA%\Skate`. | PC only. PS4 equivalents (PSN/NP sign-in, save data) to study separately if needed. |
| — | later | TLS CA injection (phase 2), InitFS key (phase 3) | `protossl.h`, `initfs.h` | `protossl::set_ca_cert`, `initfs::key` | — | Out of phase 1. |

## Status on PS4 (CUSA37423 01.25)

| # | Result | Confidence | Note |
|---|---|---|---|
| 1 | OnlineEnabled is `return true` with no data. All 5 sites found on PS4 with the branch constant-folded. Leaf + Flow adapters located via the `getIsOnlineEnabled` GUID. | `sûr` (4 sites), `probable` (backend) | `global_offline_online_enabled.md` |
| 2 | `dispatch` `0x03ca4730`, `send` `0x02f90cb0`, call site `0x02f91152`. Needed only if the backend_predicate patch is applied. | `probable` | `progression_service_guard.md` |
| 3 | `rs_check_entitlements` `0x02dcf2c0`, `request_builder` `0x03e25230`. The response handler is not `continuation_callback`. | `sûr` / `sûr` / `probable` | `progression_check_entitlements.md` |
| 5 | `has_entitlement` = `0x02ef52c0`. `entitlements_ready` inlined at 5 places, all reading `mgr+0x220`. Only writer after construction: `rs_entitlements_on_response` `0x02f13680` (sets 1). Proposed: hook `rs_entitlements_request` `0x02ef4530`. | `sûr` / `probable` (writer completeness) | `profile_entitlements.md` |

Async prepare character: success value inlined at `0x02ef04d4`; patch = retarget 2 `je`. Backend predicate: needs a trampoline (recreate `this+0x588`, R13=this, jmp `0x03adb840`).

Entry 4 (play events): `rs_play_event_load` `0x02f91350`, `rs_play_event_on_load` `0x02fa2950` (complete_load+cache inlined), `ready` inlined 7× on `mgr+0xb8`, setting cache `0x0d136db0` (`sûr`, see `profile_play_events.md`).

Entry 7 (onboarding/starter): `rs_register_onboarding` `0x02f28990`, `rs_apply_onboarding` `0x02f2c410` (signature changed), `rs_init_starter_loadout` `0x04121630`. Expression-VM hook not mapped (see `profile_onboarding_starter.md`).

Entry 9 (user values, Update 1.29): shared getter `rs_user_value_get` `0x3351e30`, shared setter `rs_user_value_save` `0x1fd36e0`,
typed setters and the three save services, `probable` (see `profile_user_values.md`).

Entry 10 (cosmetic presets, Update 1.29): `rs_load_cosmetic` `0x1f6e7f0`, `rs_save_cosmetic` `0x1f74a80`, `probable`
(see `profile_cosmetic_loadouts.md`).

Entry 6 (session-failure menu): not found on PS4, `à vérifier` (see `runtime_menu_session_failure.md`).
Design of the common module: `design_local_backend.md`.

Key PS4 globals: `engine::backend_services` = `0x0d1a41e8`, client game manager = `0x0d1b2348`,
entitlement-manager system offset = `0x0d168dd0`, onboarding system offset = `0x0d1702b0`, loadout manager = `0x0d1afa40`, play-event system offset = `0x0d184828`, play-event setting cache = `0x0d136db0`,
context map root = `0x0d10d4f8` (hash `0xbf0f9789` lookups inlined).

## Phase 1 status — first offline game session (2026-10-11, run 454, artifact CI 453, commit e382640)

User test: after "Démarrer" the game loads San Vansterdam (Root + `BAM_LevelRoot`), starts the base tutorial (robot mascot),
the skater is controllable and moves through the city; stable. The session-join error dialog still flashes on the title screen
before the load. Working `config.ini` saved as `work/config.ini.run454_working`.

Keys that make it work (all `validé console` together in run 454):
`patch_flow` (#1 Flow adapters), `client_tick`, `enable_chunks` (PlayGo, `runtime_playgo_chunks.md`), `local_entitlements` (#5),
`local_play_events` (#4 readiness), `starter_loadout` (#7 starter loadout), `session_fail_bam` (#6, with `level_request=0`,
`lm_level=bam`), `async_prepare` (#1 async prepare character).
Not shown to be needed (kept from earlier experiments): `patch_readiness`, `notify_entitlements`, `expr_trace`, `log_event_send`,
`hook_level_request`. Must stay off: `log_async_prepare` (stalls the game, run 452).

Still open for phase 1: hide the session-join dialog; save the profile and progression in `/data/ReSkate/` (play events send/load,
onboarding replay #7, cosmetics/loadout #10, settings #9, progression #11); trim the diagnostic keys.

## Comparison with ReSkate, 2026-10-19 (Skater/ and the ImGui overlay excluded: ported separately)

Ported since the list above: placements save and restore (`local_placements`, `objects_placements.md`), challenge goals from the
saved progress (`complete_challenges` now 0), plus everything in `RS_CONFIG`.

Not ported, on purpose:
- `progression_service_guard`: only needed with the `backend_predicate` OnlineEnabled site, which the plugin does not patch.
- Gameplay settings ECS hooks (`gameplay_get/set_*`) and `get_bool`/`set_bool`: on PS4 the save services exist and
  `local_user_values` saves and reloads their values (seen in the 2026-10-19 log). To check on console: that a gameplay setting
  changed in the menu survives a restart; port the ECS hooks only if it does not.
- Build Kit limits (`local_buildkit_limits`): optional in ReSkate, off by default.
- Build Kit labels (`local_buildkit_labels`): fallback texts; only if names are missing in the Object Browser on console.
- Local music (`Music/`), developer board/hoodie, item browser: comfort features, not offline.
- PC guards (`load_error_guard`, `mesh_unload_guard`, `unload_guard`, `texture_handle_limit`, `preset_lookup_guard`):
  fixes for PC crashes; only if the same crash shows on console.
- User value type 6 (`Breadcrumbs_Bam`, "not saved" in the log): reversed 2026-10-21 (IDA 1.29). It is the breadcrumb trail of the
  skater (`BreadcrumbAgent` ctor `0x1fc07f0`, prefix `"Breadcrumbs_"` + level, key `LastLevelSpawn` is the same agent). The writer
  `0x1fc10c0` packs 12 floats per breadcrumb (a 3x4 transform) into a `dingo.local.BreadcrumbState` message, wraps it in a
  `eadp.foundation.protobuf.Any` (`type.googleapis.com/…`) and calls `rs_user_value_save` with a Value of type 6 (Any at value `+0x80`).
  Not ported: saving it needs the Any serializer and rebuilding the Value on load, for a purely visual trail. `probable`.

Open for phase 1 (needs a console test): the session-join dialog (`failure graph publish skipped` is in the log; does it still
flash?), the placements restore thread condition, and a full restart keeping profile, skater, progression and objects.

## Phase 1 closed (2026-10-21)

Declared finished by the user. Validated on console: offline boot, profile, hub tiles, RIP score, no session-join dialog.
Left out on purpose: Breadcrumbs trail (type 6), gameplay settings ECS hooks, PC crash guards, Build Kit limits/labels, throwdowns,
replay keyframes, world/graphics controls (see `00_triage_world_rendering_throwdowns.md`). Reopen any of them if a console test shows a need.

## Console checklist, user report 2026-10-21
OK: full restart keeps profile/progression (1), settings (2), quests and neighborhoods (6), cosmetics and loadouts (7), board wear (8).
Placed objects (3): saved, but **not restored after a restart** (restore thread condition suspected, `placements.c` `restore_next`; log needed).
Challenges (4) and news/RIP card (5) not retested here (Ex's work, not in the repo). Throwdowns (9): not shown (Ex works on it). Replay drafts (10): unknown.

## Map, bus stops, shops (2026-10-23, IDA 1.29, static)

- Bus stops: the stops were saved owned (112 entitlements) and `FastTravelPointsEnabled` was already 1, but the
  EntitlementTrigger graphs' save-service gate never reached the plugin: they call a fixed-hash native with its own record.
  Patched in `triggers.c` (see `progression_entitlement_triggers.md`). `check_users_entitlements` was never called in the run.
- Shops: map POI type `DingoMapPOIType_SkateShop` exists; no shop entitlement id is in the eboot (ids are game data).
  `entitlements.c` now logs the first lookup of each id, saved or not, so the next log shows what the map asks for.
  ReSkate has no shop feature beyond the two `Neighborhood_Unlock_Quest_*` quests (already in `quests.c`).
- Map reveal: no fog / discovery system found. No eboot string for discovered or visited map areas (`PinVisitedZones` is a
  ZoneStreamer debug setting). `DiscoverBlocksAchievement` and `Stat_UniqueAreasVisited` are user values (type 1 string)
  that scripts write; `local_user_values` already saves them. ReSkate has nothing for it either.
- Park rotation (`World/local_park_rotation`): the parks on the three lots. ReSkate sends nothing unless the player picks a
  layout in its overlay, so it is not needed offline. Not ported.
## Gameplay pass, 2026-10-23 (Settings/, Throwdowns/, Trainer/, Music/, News/, ReplayKeyframes/)

- Settings: user values and native options already saved (`local_user_values`, `local_native_settings`; user report
  2026-10-21: settings survive a restart). Added `throwdown_modes` and `local_timeouts` (ReSkate client tick,
  `settings_throwdowns_timeouts.md`) and a GAMEPLAY card in the debug menu for the engine setting groups.
  Not ported: `engine_tweaks`, `job_spin` (PC CPU/GPU pacing), `input_bindings`, `console_commands` (PC keyboard and
  console), `replay_guard` (PC crash guard, only if the crash shows on console), generic `named_settings` (no console
  on PS4; the field name hash is not FNV-1/DJB of the name, so names cannot be resolved at run time: one record per
  setting from IDA), CString native options (restoring one needs a game CString built on the game heap).
- Throwdowns: only the mode switches. `native_throwdowns` (offline catalogue and host lookup, ~1000 lines of hooks)
  waits for a console test of `throwdown_modes` (does the picker show the modes, does a throwdown start?).
  Relay, wire, lab, virtual players: multiplayer (phase 2).
- Trainer: tuning needs the EBX field names (`skater_physics_tuning.md`); practice markers need a teleport (Skater
  API work). Game speed, No Bail and noclip are already on the SKATER page.
- Music: local files, Spotify, YouTube, Plex: PC audio and web APIs, not ported. News: `local_news` already.
- ReplayKeyframes: still not found (`00_triage_world_rendering_throwdowns.md`). The `1/65536` double (`tiny_gap`) is read
  by a cluster of functions at IDA `0x20f4230..0x20fd570`, next to the ReplayKeyframes data class `0x2102960`: a lead
  for `segment_eval`, `à vérifier`.

## Console checklist, user report 2026-10-24
OK on console: placed objects restored after a restart (after `fa8c780`, `94afd55`), challenges (after `d595752`, `986b073`),
bus stops and neighbourhood rank (2026-10-23 patches), news and RIP card.
Still not reported: replay drafts, throwdown modes (`throwdown_modes`).
