# Solo throwdowns offline on 1.29 (Jam, Spot Battle, S.K.A.T.E.): adapters and porting plan

Status: read-only study of `tools/ida/eboot_129.i64` (IDA 9.4, 2026-10-31). Nothing implemented, nothing tested on console.
Extends `throwdowns_re_plan.md` (layer 1 of its section 1, steps 0-2 of its section 4) without repeating it; the network part stays in
`throwdowns_net_design.md`. Levels: `sûr` / `probable` / `à vérifier`. Module offset (`addr.h`) = IDA - `0x400000`.

Goal: one player, console off PSN, places a stock throwdown, its queue starts alone, the mode runs to its results and the player
leaves cleanly. ReSkate source: `Extension/Throwdowns/native_throwdowns.cpp` (layer 1 adapters) and
`Extension/Progression/local_entitlement_trigger_runtime.cpp` (readiness predicates, expression-hook callbacks).
`native_flag_session`, `custom_modes`, `challenge_registry`, `skate_trick_rule`, `graph_throttle` and `native_type_scan` serve the
**plugin** modes (Lua kit) and the relay; none is needed for the three stock modes in solo (`throwdowns_re_plan.md` §3 item 7).

Method used this time: the PC native **record hash** (read from the reference `Skate.exe` next to the `addr::` pointer) is searched in
the PS4 DATA records; it locates natives whose strings are not in the eboot (`mode_available`) and caught one wrong identification
(`player_info`).

## 1. The adapters and their PS4 status

| # | ReSkate adapter (why) | PS4 site | Fiche | Level |
|---|---|---|---|---|
| A1 | **Catalogue** `mode_available_hook`: without a `throwdowns_v1` mode map every throwdown becomes a Jam | native `b95a0219`, record `0xc575d08`; typed `0x24c0df0` `rs_throwdown_mode_available`, generic `0x2b52010`, fast `0x2b52120`. System = challenge owner (`+0x270` flag, map `+0xb0/+0xb8`) | `re/throwdowns_mode_available.md` (2026-10-31) | `sûr` |
| A2 | **Parameters** `parameters_hook` + completion after the graph: without them the host page never sends HostSetThrowdownParameters | native `a19bea95` = `0x258bfa0` `rs_throwdown_parameters` (the old candidate `a`); flattener `0x25a3c20`; delegate manager `0x25a3b20` = same code as `challenge_delegate_manager` (in `addr.h`); invoke and array release inlined, recipes known; allocation via `ui_alloc` + `ADDR_STRING_ALLOCATOR`, strings via `string_assign`, `ADDR_EMPTY_ARRAY` | `re/throwdowns_parameters_request.md` (2026-10-31), `re/throwdowns_container_lookup.md` | site `sûr`; element bytes `+0x10..+0x1d` `probable` |
| A3 | **UI player lookup** `player_info_hook`: otherwise the client registration retries QueryValidHostPlayer forever | native `ac72da4d`, record `0xc5d06a8`; typed `0x23f3ad0` `rs_ui_player_info_by_id` `u64(u32)`, generic `0x2feba30`, fast `0x2feba90` (functions created). Table in the UI manager `+0x18/+0x20` | `re/throwdowns_player_info.md` (2026-10-31 correction) | `sûr` |
| A3b | `service_player_info_hook` (leaderboard row names) | **not found as a function**: Clang inlined the hash walk into its callers. Only fix: put the local `{id, model}` node in the UI manager table, or accept blank row names | same | not found (inlining) |
| A4 | **Others allowed** `others_allowed_hook` | native `7d0a4c0e`, typed `0x2462140` + generic/fast | `re/throwdowns_others_allowed.md` | `sûr` |
| A5 | **Single-player queue** `debug_variable` row `Throwdowns.SinglePlayerQueue` | row `0xbfbd490` (RELRO), 1-byte stub. The static list stores the row's **address**, so a patch in `plugin_load` is seen later | `re/throwdowns_debug_variable.md` (2026-10-31) | `probable` |
| A6 | **Event loop-back** in `send_event_hook`: host-targeted events have an empty EID offline and are dropped | `rs_send_networked_event` `0x2339790`, one function for both realms (server path `qword_CA30D48` → `sub_25FF280`/`sub_25FF710`); the route-1 empty-EID drop is the same as on PC | `re/throwdowns_event_loopback.md` (new), `re/coop_send_networked_event.md` | `probable` |
| A7 | **Readiness** `native_throwdown_ready` (IsOnline / IsSessionReady inside six ThrowdownRegistration / ActivityDataService graphs) | already patched by `src/features/progression/triggers.c` (connection native and fixed-hash save native, `re/progression_entitlement_triggers.md`); only the graph whitelist must grow. Graph hashes / layouts are game data | `re/progression_entitlement_triggers.md`, `re/throwdowns_realm_constants.md` | natives `probable`; 1.29 graph keys `à vérifier` |
| A8 | **Solo start predicate**: graph `0x1a0c8c31` output forced true while a one-player host queue waits | expression hook exists (`execute_expression`, `src/runtime/expressions.h`); hash and 10-u32 layout are game data | - | `à vérifier` (log) |
| A9 | Lifetime / solo exit cleanup (`complete_solo_client_exit`, `player_in_activity_hook`) | `rs_player_in_activity` (3 copies, `sûr`); in-activity flag `+0xf4`; **group and idle vars not found** | `re/throwdowns_player_in_activity.md` | partial |
| - | `apply_throwdown_strings` (S.K.A.T.E. title text) | not searched (cosmetic) | - | - |

Missing ReSkate helpers, now covered without a new function: `delegate_copy/destroy` (manager op 1/0), `delegate_invoke` (inline recipe),
`array_allocate` (`ui_alloc`), `string_assign_chars` (`string_assign`), `array_release` (inline recipe), `empty_array` (`ADDR_EMPTY_ARRAY`).
Server player for "sole offline player": `rs_find_player_by_id` / `rs_player_id` offsets (`re/throwdowns_find_player_by_id.md`); the PC
identity-stub check `0x7ff930` does not apply (vtable slot `+0x18`).

## 2. Porting steps (one feature per step, each validated on the console before the next)

Every step: bytes or slot values checked before patching, otherwise log an error and continue without it (CLAUDE.md). Record slots are
in DATA (`triggers.c` already does this kind of slot replacement); body hooks only where a slot cannot work. Game functions are only
called from game-called hooks or `client_tick`.

0. **Stage 0 probe, log only** (= `throwdowns_re_plan.md` step 0, now with exact sites). Log-only replacements on the slots of A1 (mode
   string + original answer), A2 (graph hash of the calling expression, output/callback values), A3 (id + original answer), A4, and
   enable `coop_probe` (A6: hash, route, realm, EID empty or not) plus the graph hash/layout of every expression whose key is unknown
   while a throwdown is placed. **Test**: open the throwdown picker, try Jam, Spot Battle, S.K.A.T.E. Expected in the log: which mode
   strings A1 receives, whether A2 is called from graph `0x091ea871`, which ids A3 gets, the server-realm route-1 events with empty EID,
   and the 1.29 keys/layouts of the A7/A8 graphs.
1. **A1 catalogue.** Answer true for the three ids when the original says false. **Test**: picking Spot Battle or S.K.A.T.E. keeps that
   mode (no longer turns into a Jam).
2. **A4 others allowed.** True offline. **Test**: no visible change expected solo; the log shows the call; nothing regresses. (Cheap,
   needed later for joins; may be merged with 1 if the user prefers fewer tests.)
3. **A7 readiness.** Add the 1.29 throwdown graph keys from step 0 to the `triggers.c` whitelist. **Test**: after placement the
   registration flag/marker appears and can be interacted with.
4. **A2 parameters.** Keep the callback (manager op 1) when the container lookup is null and the graph is `OnPopulateTDParams`; after
   that expression returns, build the 21-entry array (`native_throwdowns.cpp` table), invoke, release, destroy the copy (op 0).
   **Test**: the host page shows the parameter rows (Rounds, TurnDuration, MaxPlayers...) and the placement is accepted (queue opens).
5. **A3 UI player lookup.** Answer the local `UIPlayerInfo` model (`player_info_local`) for the sole local player's id when the original
   returns 0. **Test**: the placed throwdown stops retrying the host lookup (log), the host card shows the player's name.
6. **A6 loop-back.** In the existing `send_networked_event` hook: server realm, route 1, empty EID, hash in the throwdown list from step
   0 → call the original with route 0. **Test**: the host receives its own queue/announce events (waiting card, start button state).
7. **A5 single-player queue.** Patch the RELRO row (`mprotect`) in `plugin_load` to a 1-byte replacement answering 1 for
   `Throwdowns.SinglePlayerQueue`. **Test**: the queue counts down and starts with one player.
8. **A8 solo start predicate** only if step 7 is not enough (the start button stays locked). **Test**: start pressed alone starts.
9. **Full run per mode**: Jam, then Spot Battle, then S.K.A.T.E., each to its results. **Test**: results screen, leave, place another.
10. **A9 exit cleanup** only if step 9 leaves the player stuck "in activity" (pause menu shows Quit, markers blocked). Needs the
    group/idle client vars first (new fiche). **Test**: after a solo throwdown ends, free roam menus are normal.
11. A3b leaderboard names only if step 9 shows blank rows.

## 3. Open questions and blockers

1. **Game data drift** (blocks A7, A8, A6's hash list): every graph key, 10-u32 layout and event hash in ReSkate is PC 0.32.2 data.
   Step 0 must produce the 1.29 values; nothing can be checked statically.
2. A6: does route 0 on the server path (`sub_25FF280`) reach the local client as on PC? Static reading did not settle it.
3. A5: when the row is resolved into graph native tables (consumer of the static list `qword_CBD2E58` not identified). Patching in
   `plugin_load` should precede it.
4. A2: the raw 14 bytes `+0x10..+0x1d` of each element: floats + "enabled" flag at `+0x1d` assumed from PC.
5. A1: the typed pointer also sits in an unidentified table at `0xc535bc8`; if the VM calls through it, a body hook is needed instead of
   slot patching.
6. A3b and A9: inlined lookup and the missing group/idle offsets; both only matter if the console test shows the symptom.
7. Whether the stock picker on 1.29 shows Spot Battle / S.K.A.T.E. at all depends on `EnableSpotBattle/EnableSKATE` (already written by
   `engine_settings.c`): step 0 answers it.

IDA changes made by this study (no save): functions created at `0x23f3ad0`, `0x2feba30`, `0x2feba90` (local `add_func`, no
re-analysis); renamed `rs_throwdown_mode_available{,_generic,_fast}`, `rs_ui_player_info_by_id{,_generic,_fast}`,
`rs_throwdown_parameters` (was `rs_throwdowns_request_a`), `rs_throwdown_parameters_response`, `rs_throwdown_parameters_delegate_manager`;
correction comment on `rs_player_info_find_typed` (`0x23f4020`, native `50b5ebff`, not `player_info`).
