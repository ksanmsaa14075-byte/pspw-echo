# Offline missions and solo challenges: study and ordered plan (1.29)

Status: **2026-10-31, console: solo challenges start and run** (build `27ab4c0`, user report, no log kept). Below is the study
as written before that test; section 3's block is gone. Missions with challenge steps still to be checked.

Original status: **study only, nothing implemented, nothing tested.** Written 2026-10-31 from `reference/ReSkate`, the plugin
sources, `notes/re/`, the console logs kept in the repo (`orbiskate.log` 2026-10-30, `ppl_logs/*` 2026-10-29/30) and
read-only IDA work on `tools/ida/eboot_129.i64`. Addresses only from existing fiches or the new fiche
`notes/re/progression_challenge_counts.md`. Confidence labels: `sûr` / `probable` / `à vérifier`.

## 1. What ReSkate does

Solo challenge (PC, `Extension/Progression/local_challenge_runtime.cpp`, hooks installed in
`Extension/Profile/local_profile_runtime.cpp:606-611`):

| Hook | PC addr:: | Role |
|---|---|---|
| `challenge_available_hook` | `profile::challenge_available_contract` `0x80a200` | local catalog id → its `available` flag. **Not inlined on PC**, so the client start request (`native_throwdowns::challenge_start_request` `0x7f3dd0`, `RequestStartSoloChallenge`) also sends `available = 1`. |
| `challenge_select_hook` + `challenge_lookup_hook` | `0x79c160`, `0x7905b0` | force the "populate from the authored prefab" path for local ids. |
| `challenge_begin_hook` / `challenge_end_hook` | `profile::challenge_begin_contract` `0x7ab040`, `challenge_end_contract` `0x7ab290` | answer the AMP begin/end requests locally, save attempt / goals, deliver the callback on the client thread, deliver `OnAmpActivityEndRecieved_Global` itself. |
| `challenge_counts_hook` | `profile::challenge_counts_contract` `0x803ec0` | zero the `ChallengeCounts` output before the native, which may not write it. |
| catalog hydration | `local_challenge::*`, `challenge_insert/index_insert/dispatch` | build the activity catalog from the content cache. |

Nothing else sits between the start request and begin: the server realm's `StartChallenge`
(`native_throwdowns::start_challenge` `0x593d2b0`) is only hooked for co-op. Solo works on PC with just the table above.

Missions (`mission_progression_override.cpp`, `Extension/Profile/local_profile_missions.cpp`): the 24 quest ids
(20 `Base_CH0x_Mxx`, 2 `Neighborhood_Unlock_Quest_*`, 2 `Ent_Intro_Q03_*`). Hooks on `mission_progression::quest_lookup`
(`0x825750`) and `component_query` (`0x276c4f0`) apply the **saved** QuestState (0 or 5 = Claimed) at the expression
lookup, and save a completion when a saver is set; an overlay can mark a mission done / not done (reset applied once per
fresh entity). The quests' own steps run natively; story missions contain challenge activities
(`Base_CH01_M05_OTS01`, `Base_CH02_M04_Slam01`, ... are in the challenge catalog), so **missions with a challenge step need
the solo challenge start**. `progression_service_guard` (null progression service skip) is PC-only need (see
`notes/re/progression_service_guard.md`).

## 2. What the PS4 already has (1.29)

| Piece | PS4 | State |
|---|---|---|
| Catalog hydration (355 challenges, kinds, criteria, neighborhood index) | `challenges.c`, `progression_challenge_catalog_natives.md`, `progression_challenge_owner.md` | works (log 2026-10-30: `355 added ... ActivityListUpdated sent`) |
| select (authored prefab path, name/kind) | `rs_challenge_select` `0x1fdf930` (buckets emptied during the call) | logged on console 2026-10-27 |
| available | `rs_challenge_available` `0x20bf8a0` hook | `local, returned 1` on console |
| start request `available` | inlined in `rs_challenge_start_request_a|b` (`0x20df510` / `0x20df9e0`): patch of the "no service" branch + hook `rs_challenge_service_has` `0x2f6cb00` (39c0e20) | patch applied; **service_has hook never tested on a start** |
| server StartChallenge | `rs_challenge_start_server` `0x280e6d0` (log hook) | 2026-10-27: `coop 0 ... host 3 available 0 contest 0` |
| begin / end answers + save + completion delivery | `rs_challenge_begin` `0x2040980`, `rs_challenge_end` `0x2040fd0`, `save_db_challenges.c` | never reached since 2026-10-27 |
| messaging request after end (crash) | `challenge_messages_request` patch | in place |
| counts | — | **missing**, located now: `rs_challenge_counts_worker` `0x1fe3ef0` (offset), `probable` |
| missions | `quests.c` (tick, 24 ids, restore Claimed, auto-save state ≥ 4 as 5), `save_db_quests.c` | validated by the user 2026-10-21 (quests survive a restart) |

Note: `00_offline_inventory.md` (user report 2026-10-24) says "challenges OK (after d595752, 986b073)", and the
2026-10-23 crash report was at the end/quit of a running challenge. So **some** challenge start reached the end flow
on 2026-10-23/24; on 2026-10-27 the two ids tried (`Plot-014-Line-02`, `S05-MPR-Session-001`) never began. Which
challenges ran on 10-23/24, and with which build (the inventory says "Ex's work, not in the repo"), is unknown.

## 3. Root-cause hypotheses for "no `challenge begin`"

Ranked, each with what would confirm it.

1. **`available` sent as 0 (most likely; fix already built, untested).** Log 2026-10-27 (765f73e): `StartChallenge
   (server) ... available 0`. The start request took the service path (`rs_challenge_service_has`, real service, id not in
   its map → 0); the "no service" patch never applied. On PC this flag comes from the hooked `0x80a200`, so ReSkate always
   sends 1 for a local id. 39c0e20 hooks `rs_challenge_service_has` (local id → 1). No log in the repo shows a start with
   that build (`orbiskate.log`, `ppl_logs/*`: `service has ... native` lines only, no `select` / `start request`).
   Confirm: `StartChallenge (server): ... available 1` followed by `challenge begin`.
2. **The server graph needs more than `available`.** `rs_challenge_start_server` is a script-overridable method: the start
   logic is a VM graph (game data), see the 2026-10-31 section of `progression_challenge_available.md`. If (1) gives
   `available 1` and still no begin, something else in that graph stops it (series/contest state, participant EID,
   a server-realm service). Confirm with a run-time trace of the server-realm graph (existing `expr_trace` machinery),
   not statically.
3. **Every criterion pre-completed.** Log 2026-10-30: `1859 criteria (1859 completed, complete_challenges=1)`; the
   `RS_CONFIG` default is `complete_challenges=1` (`src/core/config.c`), although the inventory says 0. A graph that sees a fully completed
   challenge may refuse to start it. Confirm: same start with `complete_challenges=0`.
4. **The ids tried are special.** `S05-MPR-Session-001` (season 5, "MPR") and `Plot-014-Line-02` vs whatever ran on
   10-23/24. Confirm: try a story-mission challenge (`Base_CH01_M05_OTS01`) and a plain `Plot-00x-OTS-0x`.
5. **`gameplay_activities` off by default since eadd7d9 (2026-10-30).** b9c5cc9 (10-23) turned it on because challenges had
   no marker; it is off again "as ReSkate". With it off, markers / activity spawns may be missing again. Confirm: marker
   visible in the world and on the map with the current default.

## 4. Ordered porting steps (one feature per step, each validated on the console before the next)

Every test: console off PSN, `log_challenges=1`, send the log (`orbiskate.log`).

0. **Test the current build (no code).** Start, on foot, one local challenge of a plain type (`Plot-00x-OTS-0x`), then a
   story one (`Base_CH01_M05_OTS01`). Read in the log: `challenge start request`, `challenge service has '<id>': local,
   returned 1`, `StartChallenge (server): ... available 1`, then `challenge begin` / `challenge end` / `completion
   delivered`. Also note whether the markers are there with `gameplay_activities` off. This decides between H1 and H2-H5.
1. **If no `available 1`:** check that the hook really sits on the path (`service has` line for the started id) and that
   `challenge_available` / `service_has` return 1 for that id (catalog `available` true). Fix in `challenges.c` only.
   Test: same as step 0.
2. **If `available 1` but no begin:** a run-time trace of the server realm after `StartChallenge` (graph keys and the
   natives they call; the begin native is reached only through the VM). Retry once with `complete_challenges=0` (H3).
   Test: log of one start with the trace on; outcome is an RE fiche naming the blocking node, then its own step.
2b. (Only if step 2 shows the VM path) hook point candidates: native pointer at method table `+0x40` of the coordinator
   component (`rs_challenge_start_server`), to log which implementation runs. `à vérifier`, needs IDA work first.
3. **Begin → end → save.** Once `challenge begin` shows: finish one challenge, quit one early (square), restart the game.
   Test: `challenge_progress` attempt +1, goals merged, a receipt row, markers still on the map, no crash, pause menu opens.
4. **`ChallengeCounts` zeroing** (`rs_challenge_counts_worker`, new fiche, `probable`): add the site to `addr.h` with its 32
   bytes, detour 20 bytes, `memset(out, 0, 0x14)` then original. Test: open the map / neighborhood progress for each
   neighborhood, values plausible (no huge numbers), no crash.
5. **Missions with a challenge step.** Play `Base_CH01_M05` (or the first chapter mission that needs a challenge) to the end.
   Test: the mission's challenge begins and ends, `quests: 'Base_CH01_M05' state N saved as claimed`, still claimed after a
   restart.
6. **Mission reset / completion from the menu** (ReSkate `set_local_mission_completed`, `reset_local_mission_hydration`):
   optional, only if the user wants it. `quests.c` today never writes 0; a reset must be applied once per fresh entity
   (ReSkate `profile_resets`), else the mission is pinned to 0. Test: mark one mission not done, reload the level, it can
   be played again and its new completion is saved.

Co-op challenges (`notes/coop_challenges_plan.md`) start after step 3.

## 5. Open questions

- Which challenge ids ran on 2026-10-23/24 ("challenges OK"), with which build? If they started without the 10-27
  patches, H1 is wrong and the 10-27 ids are the problem (H4).
- `complete_challenges` is 1 in `RS_CONFIG` (`src/core/config.c`), the inventory says 0: which one is intended?
- Does a challenge marker still appear with `gameplay_activities` off (eadd7d9)?
- `S05-MPR-*`: a multiplayer-only series? (no static answer, the ids are data).
- Server graph behind StartChallenge: is the method table's native pointer (`+0x40`) set, or does it always go to the VM
  (`+0x30`)? Needs a run-time read.
- Missions: do the mission graphs read QuestState before the first `sync_quests` tick (ReSkate applies the state inside the
  lookup)? Validated restart behavior suggests not a problem, unproven for a mission in progress.

## 6. Functions located in this study

| Name | IDA ea | Offset | Confidence | Fiche |
|---|---|---|---|---|
| `rs_challenge_counts` (PC `0x803ec0`) | `0x24c0310` | `0x20c0310` | `probable` | `notes/re/progression_challenge_counts.md` |
| `rs_challenge_counts_worker` (PC `0x1407918c0`) | `0x23e3ef0` | `0x1fe3ef0` | `probable` | same |
| `rs_flow_challenge_counts_a|b` (VM adapters) | `0x2b512d0` / `0x2b51370` | — | `probable` | same |

No new function sits on the solo start path: everything ReSkate hooks for a solo start is already located on PS4; the
remaining unknown is game data (the StartChallenge graph).
