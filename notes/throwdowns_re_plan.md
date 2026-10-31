# Throwdowns with other players on 1.29: reverse study and porting plan

Status: read-only study of `tools/ida/eboot_129.i64` (IDA 9.4, 2026-10-28), nothing implemented, nothing tested on console.
Levels: `sûr` / `probable` / `à vérifier`. Module offset (`addr.h`) = IDA - `0x400000`. SysV ABI on PS4, Windows x64 on the PC reference.
Reference read: `reference/ReSkate/Extension/Throwdowns/{native_throwdowns,native_flag_session,native_type_scan,native_throwdown_lifetime,
session_marker_actions,native_flag_spawn,throwdown_lab,throwdown_relay,virtual_player_names}` and
`Engine/Game/Build/20260929/native_throwdowns.h`. Companion notes: `notes/throwdowns_net_design.md` (wire / relay design),
`notes/coop_challenges_plan.md`, fiches `notes/re/throwdowns_*.md` (one per function, written by this study).

## 1. How ReSkate does it (what must exist natively)

Every machine runs the **real native throwdown** on its own in-process server realm. Remote players are *virtual participants* (ids
without a native player); their joins, starts, leaderboard rows, turn ends and S.K.A.T.E. attempts are **replayed on the local copy** by
injecting game events (`throwdown_lab`: event types found by a heap scan, built with `type_construct`, sent from the next client-realm
expression). Offline adapters (`native_throwdowns.cpp`) answer what the missing EA backend would answer.
Four layers:

1. Offline adapters on natives (catalogue, parameters, UI player lookup, "others allowed", single-player queue switch, event loop-back).
2. Lifetime / UI presence (`native_throwdown_lifetime.h`: pure logic, plus writes to the client player vars).
3. Flag session (`native_flag_session.*`): drives the stock Spot Battle setup page and the flag placement for **plugin** modes. Not needed
   for the three stock modes.
4. Relay / lab: virtual participants and event replay (needs layers 1 and 2 plus event injection).

## 2. What is reachable on 1.29

| PC element (`addr::native_throwdowns`) | 1.29 | Fiche | Level |
|---|---|---|---|
| `player_in_activity` (GetPlayerIsInActivity) | **found**, 3 inlined copies (typed `0x254eed0`, generic `0x2db3a30`, fast `0x2db3b90`) | `throwdowns_player_in_activity` | `sûr` |
| `others_throwdowns_allowed` | **found**, 3 entries (`0x2462140`, `0x2a1ec10`, `0x2a1ec80`), offsets `+0x100/+0xfa` as PC | `throwdowns_others_allowed` | `sûr` |
| `container_lookup` (`throwdowns_v1`) | **found** `0x23dbf80`, `services+0x490` as PC | `throwdowns_container_lookup` | `sûr` |
| `parameters` (mode parameters request) | **2 candidates** `0x258bfa0` / `0x258cbe0` (two `throwdowns_v1` methods) | `throwdowns_parameters_request` | `probable`, which one `à vérifier` |
| `player_info` (GetUIPlayerInfoByPlayerId) | **found**, different design (UI model registry, no `UIPlayerService` table): typed `0x23f4020` (new IDA function), fast `0x2fec070` | `throwdowns_player_info` | `probable` |
| `service_player_info` (hash-table lookup) | **no equivalent**; it is `rs_model_find` with `rs_player_info_type` | same | `probable` |
| `send_event` (SendNetworkedEvent) | **not found**: no generic native; each event is built inline; one dispatcher = vtable `+352` of the network object | `throwdowns_network_event` | not found |
| `mode_available` | **not found** (mode ids are EBX data, not eboot strings) | `throwdowns_mode_available` | not found |
| `player_name`, `find_player_by_id`, `find_player_by_name`, `player_id`, `player_id_by_name` | **found** (`0x2525950`, `0x258d8e0`, `0x254df20`, `0x258d820`, `0x258e080`) | `throwdowns_player_name`, `throwdowns_find_player_by_id` | `sûr` |
| `player_persona_id` | not found (hash unknown) | `throwdowns_find_player_by_id` | not found |
| `leaderboard_score` / `leaderboard_write` / `component_lookup` / `leaderboard_event_handle` | **found** (`0x2b44690`, `0x24c7860`, `0x2322c00`, `0x24c55c0`); the handle getter takes no argument | `throwdowns_leaderboard` | `sûr` |
| `set_participants`, `order_participants` | **found** `0x24dd290`, `0x24dde80` | `throwdowns_participants` | `sûr` (structure) / `à vérifier` (behaviour) |
| `participants_changed` | not found (small callee of the participants component) | `throwdowns_participants` | not found |
| `parse_int` (grouped scores) | **found** (typed `0x25b1130`, 15 B only) | `throwdowns_parse_int` | `sûr` |
| `debug_variable` row (`Throwdowns.SinglePlayerQueue`) | **found**, row reversed `{ptr, hash}` in RELRO `0xbfbd490`, stub is 1-byte bool, not shared | `throwdowns_debug_variable` | `probable` |
| `start_challenge`, `challenge_start_request` | already in the plugin (`rs_challenge_start_server`, `rs_challenge_start_request_a`) | `progression_challenge_requests` | `probable` |
| `string_assign` | found `0x16eab20`; `empty_string` `byte_C8BC348` | `throwdowns_parameters_request` | `probable` |
| `string_destroy`, `string_assign_chars`, `array_*`, `delegate_*`, `type_construct/destroy`, `event_allocator`, `current_context`, `GetContextForRealm` | **not found as functions** (inlined or not searched) | `throwdowns_network_event` | not found |
| `native_type_scan` (heap scan for data-defined types by hash) | portable idea, Windows `VirtualQuery` must become `sceKernelVirtualQuery`; nothing to find in the eboot | - | n/a |
| `native_flag_session` graph / UI model hashes, `session_marker_actions` (graph hashes + 10-u32 layouts) | live in the game data, **cannot be checked statically**; the expression VM shape matches (`vm+0x30` instance, `vm+0x38` resource, `resource+0x10` hash, `+0x20` layout) | `throwdowns_realm_constants` | VM `sûr`, hashes `à vérifier` |

Differences to remember (details in the fiches):
- **Server realm hash is `0x98bdf455` on PS4** (PC `0x98be5555`). Client `0xbf0f9789` is identical.
- Client player vars: in-activity flag is `+0xf4` and PlayerId `+0xe8` on PS4, not `+0x104` / group `+0x100` / idle `+0x108` as in
  `NativeActivityUiLease` and `complete_solo_client_exit`. The group and idle offsets are **not found**.
- The player vtable GetPlayerId slot is `+0x18` (PC `+0x10`); the PC `0x7ff930` identity-stub check does not apply.
- Natives come in three entries (generic, typed, fast) and the body is inlined in each: a hook must cover all three (or the record).
- The dev-variable row is `{ptr, hash}` (PC `{hash, ptr}`) and its stub copies one byte.
- PlayerId is passed by pointer / 64 bits in the UI lookup; in the others it stays `u32`.

## 3. What is missing (blocks the online part)

1. **Event send and injection.** No `send_event` function: the `Create/Update/HostSet/ForceStart` filtering and the empty-EID loop-back
   (needed offline, since every EID is empty) must hook the vtable `+352` dispatcher or the per-event inline senders. The lab's
   injection (queue an event the local client sends to its own server) needs `type_construct`, `type_destroy`, `event_allocator`, the heap
   scan for the event types and the per-event payload layouts. None is located.
2. **Throwdown event hashes** (`7fac81bb`, `dc10392b`, ...) and graph hashes are game data. The 1.29 data may differ from PC 0.32.2: they
   must be re-derived from logs of the real graphs (an `execute_expression` log hook already exists in the plugin).
3. `mode_available` / which of the two parameter requests: both have a fallback (log a runtime hit).
4. Client player vars (group / idle) and the "activity UI lease" writes.
5. `player_persona_id`, `participants_changed`, `delegate_*`, `array_*`, string destroy helpers.
6. UI side: the PC adds its own native pages (`NativeMenu/throwdown_menu`, `native_hud_selection`) for lobby, markers, waiting card. The
   PS4 plugin has only the overlay (`features/overlay/`); for the three stock modes the stock UI is sufficient once the adapters work.
7. The plugin mode flag session (layer 3) is out of scope: custom modes need the Lua kit that is not on PS4 (`00_gap_inventory.md` item 24).

## 4. Proposed order (each step ends with a console test; one test at a time)

0. **Log-only probe (no behaviour change).** Add log-only hooks (checked bytes) on `rs_player_in_activity`, `rs_others_throwdowns_allowed`,
   `rs_throwdowns_container_lookup`, both parameter requests (`a`/`b`), `rs_player_info_find_typed`, `rs_find_player_by_id`, and log the
   graph hash of `execute_expression` around throwdown actions. User tests: open the throwdown picker, place a Spot Battle, Jam,
   S.K.A.T.E. (offline, console off PSN). Output: which natives are hit, graph hashes in 1.29, which parameter request is the mode one,
   whether `EnableSpotBattle/EnableSKATE` (already written by `engine_settings.c`) make the entries appear. Risk: low.
1. **Offline adapters, ReSkate step 1.** `others_throwdowns_allowed` -> true; mode parameters (answer from a static table, `mode_parameters`
   in `native_throwdowns.cpp`, needs delegate / array helpers: locate `delegate_copy/invoke` and `array_allocate` first, fiche each);
   `rs_player_info_find_*` answering the local player's model; `Throwdowns.SinglePlayerQueue` row patch. Goal: a **solo** Jam / Spot
   Battle / S.K.A.T.E. runs offline. Risks: row in RELRO needs `mprotect`; the 15-byte `parse_int` and 6-byte stub cannot take a normal
   inline hook; the group/idle vars differ.
2. **Lifetime.** Port `NativeThrowdownLifetime` (pure logic, no address) and the solo-exit cleanup using the corrected PS4 var offsets
   (find group and idle first, fiche). Needs the event-send tap (item 3.1) only to detect create/join/leave: use the `Flow`/expression
   hooks instead if the dispatcher is not ready. Risk: stuck "in activity" UI after an exit.
3. **Locate the event machinery.** Reverse `type_construct/destroy`, `event_allocator`, the vtable `+352` dispatcher class and the event type
   data (hash field), `participants_changed`. Method: callers of `rs_networked_event_ctor`, the handlers `rs_challenge_start_event_a/b`
   (event data in `a2 + [a2+16]`), and runtime capture (log the first event sent per type like the challenge probe). Highest risk of the whole
   plan: if events cannot be built from type data, fall back to capturing live event objects at their first native send.
4. **Event tap + loop-back.** Hook the dispatcher: log event hashes, port the empty-EID -> local loop-back so host-targeted events work
   offline (this is what makes a placed throwdown become visible). Test: the local host places and starts every mode.
5. **Transport.** Reliable layer + `'T'` datagrams (`throwdowns_net_design.md` stages 1-2): offers / joins / start over the relay, lobby list in
   the overlay. No native involvement yet. Can run in parallel with 3-4 since it needs no game address.
6. **Virtual participants.** Make `find_player_by_id/name`, `player_name`, `player_id*` answer for relayed ids (hooks on the typed entries of
   the found natives, plus `rs_player_info_*` for names / cards), `set_participants` / `order_participants` for identical turn order on all
   machines, event injection of `AddAIParticipantToCommunityEvent`-style joins (needs step 3). Risk: id domains (participant vs PlayerId).
7. **Jam** (score only, timer): easiest mode: relay the running score, show it in the native leaderboard through `rs_leaderboard_write`
   (found) or the overlay. 8. **Spot Battle** (turn order, rows `rs_leaderboard_write`, turn end). 9. **S.K.A.T.E.** last: needs the trick
   record (28 bytes `CompositeTrickRecord`), `skate_trick_rule` and graph throttling, i.e. the most game-data-specific code.
10. Stock-UI fixes seen in ReSkate (marker blocking, `consume_match_marker_expression`) only if the console test shows the need;
    their graph hashes/layouts must come from 1.29 logs.

## 5. Main risks

- **Game data drift** PC 0.32.2 vs 1.29: event hashes, graph hashes, marker layouts, even parameter sets. Every hash needs a 1.29 log.
- **Inlined natives, three entries each**: multiple hooks per function; short functions (15 B, 11 B, 5 B) force record patching in DATA/RELRO.
- **No send function**: step 3 may force a different tap point and a runtime capture workflow; schedule it early, the plan hinges on it.
- **Threading**: game functions only from the `client_tick` hook or from hooks called by the game (project rule); the lab's "send from the next
  client-realm expression" fits that but needs the expression hook (exists).
- **Heap scan on PS4**: `native_type_scan` assumed Windows regions; use `sceKernelVirtualQuery`, never during level load, working-set limits
  unknown. Alternative: capture type objects when the game itself sends the event.
- **Unreliable / unordered relay (1492 B)** vs the reliable ordered PC transport: reliability layer is mandatory (`throwdowns_net_design.md`).
- No console test has validated any of this; the earlier offline question "do the stock throwdown entries start on the PS4?" (stage 0 of the
  net design) is still open and decides how much of layer 1 is needed.

## 2026-10-31: solo-layer follow-up

See `throwdowns_solo_plan.md`. Corrections to the table of section 2: `mode_available` **found** (`0x24c0df0`, `sûr`); `parameters` is
copy `a` (`0x258bfa0`, `sûr`); `player_info` is **`0x23f3ad0`** (native `ac72da4d`), not `0x23f4020` (that one is native `50b5ebff`);
`send_event` found by the coop study (`0x2339790`, `probable`).
