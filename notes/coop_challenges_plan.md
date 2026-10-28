# Co-op challenges between online players: study and staged plan (1.29)

Status: **study only, nothing implemented, nothing tested on console.** Written 2026-10-28 from `reference/ReSkate`, the
plugin sources and `notes/re/`, plus two read-only IDA checks (`tools/ida/eboot_129.i64`). Every address mentioned below comes
from an existing fiche or from the IDA reads quoted here; anything else is listed as "to locate" and is **not** an address.
Confidence labels: `sûr` / `probable` / `à vérifier`.

## 0. Summary

- ReSkate does **not** replicate challenge state. Every machine runs its **own** offline server realm with the **same** challenge
  and the **other players as virtual participants** (fake player ids, no native player). It then relays only the *inputs* of each
  real player (finished attempts, slam hits, quit) and replays them on every other machine **as that virtual player**.
  Completion and the end screen are therefore computed by each machine's own server; nothing is "shared" except the start
  message and those few inputs.
- OrbiSkate already has what the transport needs: a UDP relay with slot-addressed datagrams (`online_send` / `online_recv`),
  member names (`online_slot_name`), a per-feature magic byte dispatcher (`pose_sync_tick`), remote positions (for "nearby").
- What is **missing is solo**: today no local challenge reaches `rs_challenge_begin` (console 2026-10-27, last log: `StartChallenge
  (server)` runs with `coop 0 ... available 0`, then nothing). Co-op is a strict superset of solo, so **solo must work first**.
- The *new* reverse work for co-op is a set of ~10 engine helpers (event send, event type construct, array append, player
  lookups, sender attribution, participant-change notification) that ReSkate's `throwdown_lab.cpp` uses and that are **not yet
  located on PS4**. Only `StartChallenge` is located (and its 9-argument signature is confirmed identical, see 3.1).
- 1.30 is blocked for challenges (types changed); this plan is 1.29 only.

## 1. How ReSkate PC does it

Sources: `Extension/Throwdowns/{throwdown_relay,throwdown_wire,throwdown_lab}.{h,cpp}`, `Engine/Game/Build/20260929/native_throwdowns.h`,
`Extension/Multiplayer/Hud/native_party_hooks.cpp`, `Extension/Progression/local_challenge_runtime.cpp`.
(ReSkate's own analysis docs, `analysis/coop-challenges-mp.md`, are referenced in the headers but are **not** in the submodule.)

### 1.1 Start

1. Any challenge start, solo or coop, goes through the server-realm script method `StartChallenge(coordinator, SeriesId,
   u32Array* participants, Id, bool isCoop, u64 group, u32 host, bool available, bool contest)` (`start_challenge` `0x593d2b0`
   PC). Client side: `challenge_start_request` (`0x7f3dd0`) sends `RequestStartSoloChallenge` to the local server.
2. ReSkate **hooks StartChallenge** (`start_challenge_hook`). It asks the relay (`throwdown_relay_challenge_players`):
   - guest copy (the leader already started this id): returns the leader's participant list;
   - leader (local player starts, party members nearby, `challenge_invites` on): returns the nearby players' virtual ids.
   If it returns ids, the hook appends them to the `participants` array (`array_append_u32`), forces `coop = true` and
   `available = true`, calls `set_native_challenge_coop` (so the objective list shows the coop line), tells the relay
   (`ThrowdownLocalAction::challenge_started`), then calls the original.
3. Leader's relay sends `challenge_start` (kind 10): `{leader steam id, run number, series, challenge id, contest, order[]}`
   (order = leader first, then the invited players).
4. Receiver (`on_challenge_message`): accepts only if the sender is the leader, we are in `order`, we are in the world, not
   running another throwdown/challenge, the sender is in **our party**, and invites are on; else it answers `challenge_optout`
   (11), at most one answer per leader per few seconds. If accepted it builds the virtual ids of the others, publishes the
   "guest plan", and `queue_challenge_start` makes the **local client send its own solo start request** for that id (a game
   thread job, `Job::Kind::challenge_start`). The StartChallenge hook then finds the guest plan and appends the same participants.
   If the copy has not started within 15 s: `challenge_optout` and a chat notice.
5. Virtual ids: `0x300 + session slot` (`virtual_base`, `throwdown_relay.cpp`), so the same real player has the same id in
   a given machine's copy; `virtual_eid = "rsk:v<hex>"` is the EID the begin/end requests list for them (offline every native
   player's EID is empty, so two virtual players would collide).

### 1.2 What is synchronised during the run (relay messages, `throwdown_wire.h`)

| Kind | Sender state | Replayed on the other machines as |
|---|---|---|
| `challenge_attempt` (12) | the sender's `AttemptFinishedForCriteria` payload: `CriteriaData[]` (0x14 bytes each: progress at +4, max at +8, done flag at +0x11) and `SentIndexes[]` (i32), bit-exact | the same event type sent from the local client realm, route 5, **attributed to the sender's virtual id**; the local server merges it in `ActivityBaseCriteria` (graph `0x4bc91cfd`) into that player's criteria and the team total |
| `challenge_slam` (13) | slam target identifier hit | `SlamObjectHitNetworked {Identifier, EventHandle}` as the virtual player (`TargetChallengeWipeoutLogicRule` `0xa235ec09`): disables the same target for everyone |
| `challenge_leave` (14) / `challenge_optout` (11) | quit / declined / left session | `LeaveInProgressRequested` as the virtual player (`ServerMpActivityBase` `0xad0980ba`); the local attempt goes on |
| `challenge_start` (10) | see 1.1 | see 1.1 |

Also: while a challenge is *started* locally ReSkate marks the virtual participants as having finished the onboarding
(`OnboardingSetRuleComplete`, else the server waits 30 s), it opens the `Coop` objective row (`IsCoop` in
`ActivitiesChallengeStartConfigDataModel`), and it places the other players at their celebration spots
(`CoopChallengeCelebrationRuleData.Activate` graph `0x4234de87`). Those are comfort, not core.

All of that stays unreliable-datagram friendly except start and leave (a lost start means one player never joins; ReSkate's
15 s opt-out covers it).

### 1.3 Attribution of injected events ("ordered attribution")

Server handlers name an event's sender from the connection, not from the payload, so an injected event cannot say who sent it.
ReSkate relies on the fact that client -> local server is ordered: each tracked event (its own and injected ones) is queued, and
while the handler graph of that event runs, the player-id natives (`player_id_by_name`, `player_id`, `find_player_by_*`,
`player_name`) answer the injected sender if that event is the oldest unhandled one. `handled_events` lists the pairs
(event hash -> handler graph hash); for challenges: `0xb1163054 -> 0x4bc91cfd`, `0xc867aece -> 0x48cf5628`,
`0x453fe31f -> 0xa235ec09`, `0x2ac7b512 -> 0xad0980ba`. This is the hardest part to port (see 4).

### 1.4 Completion and rewards

- The end of the challenge is the **local** server's: the local begin/end natives (already ported, 2.2) get the participant list.
  ReSkate's end request lists `{player EID, goals[]}` per participant, including virtual ones; only the local player's goals
  are saved (`finish_challenge`). A virtual player's `leave` ends only their entry, not the local attempt
  (`virtual_leave`: the plugin must not finish the local attempt for it).
- ReSkate's challenge provider grants **no rewards** ("challenge reward grants are not configured in this provider",
  `challenge_profile.cpp`): progress is goals + attempt counter + receipt. Same on OrbiSkate.
- Players are in the same coop challenge only if mod-compatible (`speed_check`, scoring mods): out of scope here.

## 2. OrbiSkate today (1.29)

### 2.1 Where challenge state lives in game memory

Fiches: `progression_challenge_owner.md`, `progression_challenge_catalog_natives.md`, `progression_challenge_requests.md`,
`progression_challenge_available.md`. Plugin: `src/features/progression/challenges.c`, `src/features/profile/save_db_challenges.c`.

- **Owner** = `ctx + dword[module+0xc639a60]`, `ctx` = `[client + ADDR_CLIENT_CONTEXT]` (= TLS context, `validé console`). Fields
  (1.29): ready byte `+0x270`, activity map buckets/count `+0x38/+0x40` (djb2 map id -> ActivityData handle), kinds map `+0x60`,
  neighborhood index `+0x100`, context backlink `+0x18`, selected ActivityData handle `+0x148`/`+0x150`, model manager `+0x1b0`.
- **Catalog**: one `ActivityData` model (+ `CriterionGroup` + one `Criterion` per goal) per local-catalog challenge, created by
  `hydrate_challenges` (`rs_model_create` + `rs_model_publish_value` + `rs_challenge_map_insert` + `ActivityListUpdated` dispatch).
  `Criterion.completed` (field 11) is seeded from `save_db_challenge_goal_done`.
- **Run-time progress** (attempt criteria, team total) is held by the *server realm's* activity graphs (`ActivityBaseCriteria`),
  not by those models: it is the per-activity script state of the local hosted server. The plugin never reads or writes it.
- **Persistent state** (`save_db`, SQLite via `save_db_challenges.c`): `challenge_progress` (attempt counter, completed goal
  ids), `challenge_receipts` (goals of the last completed attempt). API: `save_db_challenge_begin(id)` -> attempt,
  `save_db_challenge_end(id, attempt, goals[], n)`, `save_db_challenge_goal_done`.

### 2.2 Existing hooks (all `local_challenges=1` / `log_challenges=1`, all checked-bytes sites)

| Hook / patch | IDA / offset | Role today | Use for co-op |
|---|---|---|---|
| `challenge_begin` / `challenge_end` | `0x2440980` / `0x2440fd0` (`0x2040980`/`0x2040fd0`) | answer locally, queue to the client tick, save, run the VM callback via the game's own invokers; parse `{player, goals[]}` participants | the place to **ignore virtual participants** when saving, and to not finish the local attempt on a virtual leave |
| `deliver_challenge_completion` | expression hook on graph `0x388b3076` | dispatch `OnAmpActivityEndRecieved_Global` (event hash `0x24eed77c`) because the empty EID is rejected | unchanged; the local player's own end |
| `challenge_select` | `0x23df930` | force catalog miss -> authored prefab, name the activity | unchanged |
| `challenge_available`, `challenge_service_has` | `0x24bf8a0`, `0x2f6cb00` | local catalog id -> available | unchanged |
| `challenge_start_unavailable_a|b` (patch) | `0x20df5b8` / `0x20dfa88` | `xor ebx,ebx` -> `mov bl,1` | unchanged |
| `challenge_start_request_a|b` (log) | `0x20df510` / `0x20df9e0` | log only | **client-side injection point**: a guest copy must call one of these (see 3.2) |
| `challenge_start_server` (log) | `0x2c0e6d0` | log only; arguments `(coordinator, series, participants, id, coop, group, host, available, contest)` | **the co-op injection point** (same as ReSkate's `start_challenge_hook`) |
| `challenge_start_server_alt` (log) | `0x20dfce0` | log only (`DingoActivitySettings` byte `+135` path) | the other server start path, same participants |
| `challenge_messages_request` (patch) | `0x20464f0` | always "no service" | unchanged |

IDA confirmation (2026-10-28, read-only): `rs_challenge_start_server` `0x2c0e6d0` decompiles to the same thin script-method
thunk as PC `0x593d2b0` (9 arguments `a1..a9` = coordinator, series, participants, id, coop (`uint8`), group (`i64`), host
(`u32`), available, contest; then a vtable dispatch). The 1.29 log line `coop 0 group 0x0 host 3` matches. Confidence
`probable` (no run with coop = 1). Strings `DingoActivityType_CoopChallenge` (`0xa58664b`), `IsCoop` (`0xa580dd9`),
`EnableCoopChallengeInteractables` (`0xa59b447`), `EnableCoopChallengeSyncTimer` (`0xa59b468`) exist in the eboot: the
**native coop machinery shipped on console**; the event and graph names (`AttemptFinishedForCriteria`, `SlamObjectHitNetworked`...)
have no string in the eboot (they are hashes in game data, as expected).

### 2.3 Online transport (what carries messages)

- `online_send(dst_slot | ONLINE_BROADCAST, data, len)` / `online_recv(&src_slot, buf, cap)`: unreliable, unordered datagrams
  <= 1492 B through the backend's UDP relay. **The sender slot is given by the relay** (a peer cannot spoof it).
- One reader only: `pose_sync_tick` drains `online_recv` and dispatches on `buf[0]`. Magic bytes already used: `P` pose, `B` board,
  `C`/`K` cosmetics, `V` voice, `O` session objects, `M` chat. A challenge feature takes a new byte (suggest `'H'`; to check it is
  free in `src/features/*` and in `backend/relay.go`'s own control datagrams before use).
- Members: `online_members`, `online_slot_name(slot)`, `online_peer_present(slot)`, `online_is_host()`; the relay tells join/leave.
  There is **no party concept**: "a session is the party" (`00_gap_inventory.md`, row 50). Only `OnlineMember.tag` ("creator") exists.
- Reliability pattern to reuse: `session_objects.c` already does sequence numbers, ack, resend every `RS_SO_RESEND_US` for edits
  that must arrive in order. Start/leave need that; attempt/slam can be best-effort + resend until acked (they are idempotent
  only if the replay is de-duplicated by a per-run sequence number).
- Nearby: `pose_sync` holds each remote slot's root position (`g_rx[s].root`) and `pose_sync_slot_status`; the local position is
  captured by the same module. Co-op invite = `online_peer_present` and distance below a threshold (ReSkate: `peer.nearby`).

## 3. Design for OrbiSkate (mirror ReSkate, simplified)

Principle: **keep every machine autonomous.** Same challenge id on every machine, virtual participants for the others, relay of
inputs. No shared authoritative state, no host (the leader is only "who pressed Start").

### 3.1 Start

Leader (the player who starts a challenge while at least one session member is near):
1. `challenge_start_server_hook` (becomes functional, not log-only): ask the co-op module for the nearby slots; if any, append their
   virtual ids to the `participants` array (needs `array_append_u32`, to locate), set `coop = 1`, `available = 1`, call the original.
   Hook is on the game thread, inside the game's own call (allowed by CLAUDE.md as a hook-called-by-the-game on its own thread).
2. Co-op module broadcasts `HELLO/START{run, series, id, contest, order[slots]}` (reliable, resent until each invitee answers or leaves).

Guest:
1. Reception only queues the invite (net data in a ring, as the chat does); decisions at the client tick: in world, not in a
   challenge, challenge exists in the local catalog and is `available`, co-op toggle on (RS_CONFIG key, hard-coded in `config.c`,
   see the user's memory note), invite from a session member -> accept, else reply `OPTOUT`.
2. Accept = call `challenge_start_request_a` (or `_b`, whichever the game uses: `rs_flow_challenge_start_request` picks on a flag) **from
   the client tick** with series/id strings built as game `String`s (needs `string_assign` / `string_destroy`, to locate), exactly
   like ReSkate's `Job::Kind::challenge_start`. The StartChallenge hook then finds a "guest plan" for (series, id) and appends the leader's
   participants. Timeout 15 s -> `OPTOUT` + chat notice (`chat` has a local-notice path to reuse).
3. Both sides: virtual id per remote slot = fixed base + slot (ReSkate: `0x300 + slot`; **any** base unused by native player ids
   works, to be validated at runtime), EID `rsk:v<hex>` so `rs_challenge_begin/end` participant lists do not collide.

### 3.2 During the run

- Local capture: hook the point where the **local client sends `AttemptFinishedForCriteria` and `SlamObjectHitNetworked`**
  (ReSkate: a hook on the event send function `send_event` `0x733250` PC, filtering by event hash; it stores `Data` and
  `SentIndexes` and forwards a `challenge_attempt` message). Each message carries `{run, seq, kind, criteria bytes, indexes}`.
- Replay on the other side: build the event instance (`type_construct` through the type record, `event_allocator`), fill the two
  native arrays (`fill_native_array`), send it route 5 from the client realm **with the injected sender id** (see 4: attribution).
- `OnboardingSetRuleComplete` for each virtual participant when the local one completes it (else 30 s wait).
- `LeaveInProgressRequested` as the virtual player on `LEAVE` / `OPTOUT` / the member leaving the session (`online` leave event).
- Optional: `set_native_challenge_coop(true)` equivalent so the Coop objective row appears (`IsCoop` field of the start config
  model; the plugin already has the model helpers `rs_model_field` / `rs_model_value`).

### 3.3 Completion and rewards (per player, local)

- Each machine's server finishes the challenge on its own, from the merged criteria: `rs_challenge_end` fires with the participant
  list `{player EID, goals[]}`. The plugin (already) saves **only the local player's** goals (`save_db_challenge_end`) and delivers
  the completion event (`deliver_challenge_completion`). Add: skip participants whose EID starts with `rsk:v`; on an end that is only a
  virtual leave (`virtual_leave` in ReSkate: `leave graphs 0xad0980ba, 0x93a7f66f, 0x973edf07, 0xfc3cbd3a`) answer the callback
  but **do not** finish the local attempt.
- No reward system exists locally (nothing to grant); progress = `challenge_progress` / `challenge_receipts` + `Criterion.completed`.
  A teammate's completion does not write anything into our save except through our own server's end (which is what we want:
  each player only ever saves their own goals).
- Cheating/ownership: a remote cannot make us save goals we did not complete, because the saved goals are those our *own*
  server lists for our *own* local player. Remote inputs only move the team total / criteria of the *virtual* players.

## 4. Feasibility on 1.29 and reverse work needed

Legend: **have** = already in the plugin; **loc** = PS4 equivalent to locate by the CLAUDE.md method (strings, xrefs, decompile)
and a fiche; confidence of what is claimed below is `à vérifier` until done.

| Need | ReSkate (PC) | PS4 1.29 status |
|---|---|---|
| Transport, member names, proximity | session code | **have** (`online.h`, `pose_sync`) |
| Local begin/end answers + save | `local_challenge_runtime` | **have, but never reached** (solo broken: step 0) |
| StartChallenge hook + signature | `start_challenge` `0x593d2b0` | **have** (`0x2c0e6d0`, log-only), signature confirmed |
| Client start request call | `challenge_start_request` `0x7f3dd0` | **have** (`0x20df510`/`0x20df9e0`), call convention seen, never called by the plugin |
| Game `String` build/destroy | `string_assign` `0x1587620`, `string_destroy` `0x1586050`, `empty_string` | **FOUND 2026-10-28**: `rs_string_assign` `0x16eab20`, destroy = inline `rs_allocator_of`+`rs_free` (`coop_event_type_construct.md` 4) |
| Append u32 to a native array | `array_append_u32` `0x67c920` | **not found**; write it in the plugin (layout known, leak the old block) (`coop_challenge_start.md`) |
| Event type lookup + construct/destroy | `type_construct` `0x3dd73a0`, `type_destroy` `0x3dd7500`, `event_allocator` `0x72f6e78`, type objects captured at first send | **FOUND**: lookup by hash `rs_type_find_in_system` `0x77cee60` over registry `qword_CD7EE20[1..3007]`; construct/destroy = inline recipe with `rs_allocate` `0x16d5520`, `rs_free` `0x16d5b60`, allocator = `qword_C8BBED0` (`coop_event_type_construct.md`) |
| Event send (client -> local server, route 5) | `send_event` `0x733250` | **FOUND**: `rs_send_networked_event` `0x2339790` (offset `0x1f39790`), same `{&type, value, &route, eid}` args (`coop_send_networked_event.md`), `probable` |
| Capture of the local player's attempt / slam | hook on `send_event` | **FOUND**: detour the same function (18-byte clean prologue), filter record hash `**(*args[0])` |
| Sender attribution for injected events | player-id natives hooks (`player_id_by_name`, `player_id`, `find_player_by_*`, `player_name`, `player_persona_id`) | **natives FOUND** (`0x258d820`, `0x258e080`, `0x254df20`, `0x258d8e0`, `0x2525950`; the first two have a single hookable impl), `player_persona_id` not found; graph hashes `à vérifier` by a 1.29 log (`coop_sender_attribution.md`) |
| Virtual participant notification | `participants_changed` `0x810e30`, `set_participants`, `order_participants` | `set_participants` `0x24dd290`, `order_participants` `0x24dde80` found; `participants_changed` **not found** (possibly not needed to start) |
| Player info for UI rows | `player_info` `0x793080`, `service_player_info` `0x6d9780` | **loc**, comfort (names on the end screen) |
| Coop objective row | `ActivitiesChallengeStartConfigDataModel` `IsCoop` publish | **loc**, comfort; model helpers exist |
| Celebration placement | `CoopChallengeCelebrationRuleData` graph `0x4234de87` | optional, **loc** |
| 1.30 | | blocked (types changed) |

Risks, in order:
1. **Solo does not start** (no `rs_challenge_begin` yet). Everything below depends on it.
2. **Sender attribution.** If it cannot be ported, a fallback exists: do not replay as separate virtual players, but still show
   the teammates' progress with a plugin-side overlay and let each machine evaluate **its own** criteria alone ("parallel solo with a
   shared notice"). This loses the *shared team total*, so it is a degraded mode, not true co-op.
3. Frostbite thread rules: all game calls (`challenge_start_request`, event sends) must run from the client tick or from a game-called hook.
   The relay thread only fills rings (like `chat_receive`).
4. Server realm lifetime: virtual ids must be dropped when the activity ends (ReSkate: `end_challenge` clears the plan); a stale id
   in the next solo challenge would add phantom participants.
5. Different catalogs between players (`challenges.json` from the assets repo): the invite carries the challenge id; a guest without
   it opts out. The assets are public and identical, so this is only an update-timing edge case.

## 5. Staged plan with console test points

Rule from CLAUDE.md: each stage must work on the console before the next. Each test: console off PSN, send me the log.

**Stage 0 - Solo challenge works** (prerequisite, not co-op; owned by the existing challenge work)
- Goal: `challenge begin` is logged for a local-catalog challenge; `challenge end` -> completion; progress saved; the pause menu works.
- Console test T0: start one challenge of each type used by the co-op candidates (OTS, Line, Session, Slam...), finish and quit it.

**Stage 1 - Observe the native coop path offline** (no network, log only)
- Make the `challenge_start_server` hook pass `coop = 1` *with the local player only* (no extra participant) to see whether the
  server accepts it, whether the Coop UI appears, and which events the client sends. Log every call to the (to-be-located) event
  send with hash, to confirm `0xb1163054`, `0x453fe31f`, `0x2ac7b512`, `0xc867aece` on PS4.
- Reverse: locate `send_event`, `type_construct`/`destroy`, `event_allocator`, `string_assign/destroy`, `array_append_u32` (fiches).
- Console test T1: start a challenge solo with the log hooks; paste the log. Success = event hashes seen for attempts, no crash.

**Stage 2 - Local virtual participant, no network**
- Port ReSkate's `challenge virtual <n>` lab: StartChallenge appends one virtual id; locate and hook the player-id natives for
  attribution; replay the local player's own captured attempt as that virtual player (a debug menu action, `debug_ui`).
- Console test T2: a challenge with one virtual participant: the end screen lists two players, completion fires once, `rs_challenge_end`
  participant list contains `rsk:v...` and our save ignores it. Check `virtual_leave` does not end our attempt.

**Stage 3 - Relay protocol, two consoles/one console + a test client**
- New module `src/features/progression/coop_challenges.{c,h}` (+ a magic byte, a dispatch case in `pose_sync_tick`, an RS_CONFIG key
  `coop_challenges` hard-coded in `config.c`): `START`/`OPTOUT`/`LEAVE` with seq/ack/resend (reuse the `session_objects.c` scheme), the
  guest plan, `challenge_start_request` from the client tick, 15 s timeout, chat notices.
- Test without the in-game effect first: log only the received messages (T3a), then act on them (T3b).
- Console test T3: two players in one session, close to each other, one starts a challenge; the other is pulled in, both see the
  other as participant; quitting on one side lets the other continue.

**Stage 4 - Progress relay**
- Capture `AttemptFinishedForCriteria` and `SlamObjectHitNetworked` locally, send, replay as the virtual player; onboarding
  completion for virtual participants; de-duplicate by per-run seq.
- Console test T4: Slam challenge (targets disappear for both), a Line/OTS challenge (the team total moves when the other lands
  a criterion), completion on both consoles, both receipts saved with the right goals.

**Stage 5 - Polish** (only after T4 validated)
- Coop objective row, celebration positions, player names on the end screen (`player_info` hooks), invite UI (chat line or
  overlay prompt), opt-in toggle in the menu, 3-4 players (`max_challenge_players = 4`, so at most 3 invitees).

Not in this plan: 1.30, a backend-side challenge authority, rewards, leaderboards.

## 6. Open questions to settle before Stage 3

- Does the backend relay reserve any first byte of the payload? (check `backend/relay.go` before choosing the magic).
- Which of the two start paths (`_a` or `_b`, picked by `rs_flow_challenge_start_request` on a flag read by `sub_2C0EAD0`) is used in a
  normal offline start? Both are hooked for logging already; the T1 log tells.
- Are virtual ids `0x300 + slot` free on PS4 (native offline player ids seen: host 3)? To read from the participants array log in T1.
- Party semantic: ReSkate only invites party members; OrbiSkate has no party. Proposal: invite session members within range and with
  the co-op toggle on; the invitee always keeps the right to opt out.

## 7. IDA study 2026-10-28 (single agent, `eboot_129.i64`): result

Fiches: `re/coop_send_networked_event.md`, `re/coop_event_type_construct.md`, `re/coop_challenge_start.md`, `re/coop_sender_attribution.md`. Renamed in IDA:
`rs_send_networked_event` `0x2339790`, `rs_type_find_in_system` `0x77cee60`, `rs_networked_event_deserialize` `0x232f140`, `rs_allocate` `0x16d5520`, `rs_free` `0x16d5b60`, `rs_allocator_of` `0x16c9110`.

- The earlier "no generic send native" (`re/throwdowns_network_event.md`) is superseded: the generic native is `rs_send_networked_event` (the only one of the 9 wrapper-builders that takes the type from its operands).
- The four challenge event hashes appear **nowhere** in the eboot (every segment searched): they are EBX types, only reachable through that native (send) and through the type registry (construct).
- Real path (all pieces located, `probable`): hook `rs_send_networked_event` to capture the local attempt/slam; replay with `lookup type -> construct -> fill arrays -> rs_send_networked_event`; hook `rs_player_id` / `rs_player_id_by_name` for attribution; hook `rs_challenge_start_server` to append ids (own append helper). What is **still unproven** and needs console logs (T1/T2): handler graph hashes on 1.29, that the server accepts participant ids without a native player, and that the server resolves the sender only through the id natives.
- Remaining open items: `array_append_u32`, `participants_changed`, `player_persona_id`, the class behind vtable `+352` (not needed), `IsCoop` model publish.
- Degraded fallback (if T2 shows the server rejects virtual ids or the sender cannot be faked): **parallel solo**. Each console runs the challenge alone (solo works first), the plugin sends the local criteria progress (from the hooked `AttemptFinishedForCriteria` payload: progress at `+4`, max at `+8` of each 0x14-byte CriteriaData) over the existing UDP relay, and draws teammates' progress in the overlay. Needs only the send hook (already located); no replay, no attribution, no shared team total.
