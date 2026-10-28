# Throwdowns and co-op challenges online: design study (PS4 port)

Status: design only, nothing implemented, nothing tested on console. Everything about ReSkate below is read from
`reference/ReSkate/Extension/Throwdowns/` and `Extension/Multiplayer/` (v2.1.1). Everything about the PS4 plugin is read
from `src/features/online/`, `src/features/multiplayer/`, `backend/relay.go`. Confidence: "read in source", not "validated".

## 0. What ReSkate actually does (this drives the whole design)

- **Not host-authoritative.** Each machine runs the *real native throwdown* on its own local server. Other players are
  "virtual participants" (server id `0x300 + session slot`). A leader's drop is spawned on every other machine hosted by the
  leader's virtual id; joins/leaves are replayed as that player's; the leader's `start` starts every joined copy; scores,
  leaderboard rows, turn ends and S.K.A.T.E. attempts are *replayed* on each copy in arrival order
  (`throwdown_relay.cpp`: `Remote`, `early_remote`, `pump_challenge`). Turn order = participant order made identical
  everywhere (leader first, then by Steam ID: `throwdown_relay_order`).
- **Leader = whoever opened the drop**, not the session host. One drop per leader at a time.
- Transport: `PacketKind::throwdown`, opaque bytes (<= 4096), sent through the session host which relays once
  (`session_send.cpp: send_throwdown`, `broadcast(..., reliable=true)`). **The PC transport (Steam sockets) is reliable and
  ordered**, so `throwdown_wire` has no seq/ack/retry at all. The only repetition is soft state: `offer` re-sent every 10 s
  (`offer_interval_ms`), Jam `score` every 250 ms (`score_interval_ms`), `flag` every few seconds.
- Gating: the sender is the packet source (not in the payload); `valid_throwdown` rejects malformed messages;
  `r.peers.contains(sender)`, `m.leader == sender` checks for offer/close/start/invite.
- Consequence for the PS4: the relay is unreliable/unordered/1492 B, so a reliability layer is mandatory; and the "replay on
  native copies" model needs native throwdown hooks (queue spawn, virtual participants, leaderboard writes) that we have
  **not** reversed. `notes/re/00_triage_world_rendering_throwdowns.md` says even the *offline* throwdown menu is unverified
  on PS4 ("first step: console test, do S.K.A.T.E./Spot Battle start?"). See section 4, stage 0.

## 1. Messages and state ReSkate syncs

Header of every message: `u8 kind, u64 leader (Steam ID), u32 id` = 13 B. Sizes below are totals incl. header, from
`throwdown_wire.cpp`. "Rel" = what the semantics need on an unreliable link.

### Throwdowns (Jam, Spot Battle, S.K.A.T.E.; series `JamSession`, `SpotBattle`, `ThrowdownSkate`)

| Kind | Sender | Content | Size | Reliability need |
|---|---|---|---|---|
| 1 `offer` | leader | series (<=48), `placement` (CreateThrowdownQueueParams stream, <=1536), `settings` (<=1536), members (<=32 x 8) | 13+1+S+2+P+2+T+1+8n; **up to ~3.1 KB** | Soft state, repeated every 10 s on PC. Needs fragmentation if P+T > ~1.4 KB; first copy should be reliable (late joiners rely on repeats) |
| 16 `invite` | leader | allowed players (restricted drop, sent before each offer) | 14+8n | Same as offer |
| 2 `close` | leader | drop gone without start | 13 | Reliable (else ghost flag; repeated offers stop = timeout fallback) |
| 3 `join` / 4 `leave` | player | join/leave leader's queue (leave in a running match = quit, resolves their turns) | 13 | Reliable, idempotent |
| 5 `start` | leader | participants in order (turn order) | 14+8n (<=270) | Reliable, **critical**; everything after depends on it |
| 6 `score` (Jam) | player | running score i32 | 17 | Unreliable, latest wins (250 ms). Final value must be reliable |
| 7 `row` (Spot Battle) | player | leaderboard index u8, add/set flag, value i32 | 19 | Reliable, ordered per sender (add is not idempotent; dedup needed) |
| 8 `turn_end` | player | turn number i32 | 17 | Reliable, ordered after the turn's rows |
| 9 `attempt` (S.K.A.T.E.) | player | turn number, landed flag, CompositeTrickRecord 28 B bit-exact | 46 | Reliable, ordered, exactly once (replayed in the owner's turn) |
| 18 `flag` | leader | plugin-mode flag (Lua kit) | variable, small | Out of scope (plugin kit) |
| 17 `mode` | - | obsolete, still decoded | - | ignore |

Local-only events that feed these (`ThrowdownLocalAction`): created/exited/joined/left/force_started/entered/ended/
turn_started/timer_failed/quit/turn_shown. Not sent; each machine derives them from its own native server.
Other state ReSkate keeps per machine, not on the wire: `early_remote` (inputs that arrive before the local copy exists,
cap 512), 20 s `attempt_wait_ms` (a remote attempt waits for that player's turn locally), `quit` set (departed players'
turns are resolved identically everywhere: a miss in SKATE, an ended turn in Spot Battle), 30 s spawn timeouts.

### Co-op challenges (`analysis/coop-challenges-mp.md`, referenced but not in the tree)

| Kind | Sender | Content | Size | Reliability need |
|---|---|---|---|---|
| 10 `challenge_start` | leader | series, challenge Id (<=96, e.g. `Plot-014-OTS-03`), contest flag, participants (2..4, leader first) | up to ~192 | Reliable; guests answer or are declined |
| 11 `challenge_optout` | guest | declined/busy/copy failed (one per leader per 5 s) | 13 | Reliable |
| 12 `challenge_attempt` | player | `AttemptFinishedForCriteria`: CriteriaData[] (0x14 B each, <=64) + SentIndexes[] (i32, <=64) | 15 + 20c + 4i; typically ~100-200 B, **max ~1.55 KB** | Reliable, ordered, exactly once |
| 13 `challenge_slam` | player | slam target Identifier i32 | 17 | Reliable |
| 14 `challenge_leave` | player | quit its copy | 13 | Reliable |

Guests only join if the leader is in their party (`r.party`), they are in-world and not busy. Max 4 players. Also in the
same family but not needed here: `beacon` (15, 78 B, soft state with revision).

Anti-abuse: a "barred" player (flagged speed/mods) is dropped from linked throwdowns/challenges.

## 2. Proposed design for the PS4

### 2.1 Decision: plugin-owned, host-authoritative state machines, not "native replay"

ReSkate's replay model is elegant only because the game's own server code does the rules. We cannot do that until the
native throwdown queue/event/leaderboard functions are reversed and hookable (large; phase unknown). Proposal:

- **Layer A (this document): a plugin-side session protocol** with a per-game *host* (= leader, as in ReSkate) that is
  authoritative for membership, turn order, round/turn advance, timers and results. Clients are authoritative only for
  *what they did locally* (score reached, trick landed or not, criterion progress). No cheating protection beyond sanity
  limits (same trust model as ReSkate).
- **Layer B (later, optional): bridge to the native UI/server** (spawn the native flag, replay rows on a local copy)
  once the natives are reversed. Layer A's messages are chosen to map 1:1 on ReSkate's kinds so B can reuse them.
- Do NOT port ReSkate's per-machine simulation. Reason: host authority gives one source of truth over a lossy link and
  needs no replay-ordering logic (`early_remote`, `attempt_wait_ms`).

Host = leader of the drop (survives session-host changes). If the leader leaves/times out: game ends for all
("host lost"), no migration (YAGNI).

### 2.2 Identity

ReSkate keys by Steam ID (stable). The relay gives only **slot** (`b[2]` is set by the relay from the sender's peer, so it
cannot be spoofed by another client: good). A slot is reused after a leave. Use `(slot, epoch)` where epoch = game id
chosen by the leader (u16) and membership frozen at `start`: a player who leaves is marked `gone`, their slot is not
re-bound during that game even if a newcomer takes the slot (`throwdown_relay.cpp` does the same via
`departed participant keeps its id`). Display names via the existing `online_slot_name`.

### 2.3 Wire format (new datagram magic `'T'`, beside P/B/C/K/V/O/M)

All integers little-endian, like the relay header. One datagram per message batch (<= 1400 B payload, like
`RS_POSE_MTU`). Slots are 1 byte (ReSkate's 8-byte Steam IDs are not needed).

```
Datagram:  u8 'T' | u8 flags | u16 tx_seq | u16 ack_seq | u32 ack_bits | records...
flags:     bit0 = has reliable records (consumes tx_seq), bit1 = ack-only
Record:    u8 kind | u8 len | body[len]        (len <= 255; bigger bodies are fragmented, see below)
```

- `tx_seq`: per-*sender* counter over reliable datagrams (broadcast sends one datagram carrying one seq to everyone).
- `ack_seq/ack_bits`: the sender's receive state **for the destination peer's stream** (highest in-order seq received +
  bitmap of the 32 before it), piggybacked on any datagram to that peer (unicast ack-only datagram if nothing else is
  due within 100 ms). Because datagrams are broadcast, the datagram header's `ack_*` field is meaningful only in unicast
  acks; so: reliable data = broadcast or unicast; acks always unicast, 9-byte datagram.
- Unreliable records (`score`, `pose-like` heartbeats) use `flags.bit0 = 0`, carry no seq, carry a per-kind 16-bit
  `rev` inside the body; receiver keeps the highest rev.

Per-kind body (game id `g` is u16 chosen by the leader, valid with the leader's slot):

| Kind | Body | Bytes |
|---|---|---|
| `OFFER` 1 | g, mode u8 (1 Jam, 2 SpotBattle, 3 SKATE, 16.. coop), settings (mode specific: duration, rounds, turn timer s, spot pos 3 floats + radius), frag info | ~30-40, no native placement stream in layer A |
| `CLOSE` 2 | g | 2 |
| `JOIN` 3 / `LEAVE` 4 | g | 2 |
| `START` 5 | g, n u8, slots[n] (turn order), t0 (host ms, see 2.5) | 8+n |
| `SCORE` 6 (unrel) | g, rev u16, score i32 | 8 |
| `ROW` 7 | g, board u8, add u8, value i32 | 8 |
| `TURN_END` 8 | g, turn u16, final value i32 | 8 |
| `ATTEMPT` 9 | g, turn u16, landed u8, trick[28] | 33 |
| `TURN_BEGIN` 20 (host) | g, turn u16, slot u8, deadline_ms u32 | 9 |
| `STATE` 21 (host snapshot) | g, phase u8, turn u16, per-player {slot, score i32, letters u8, flags u8} x n | ~6+7n (n<=8: ~62) |
| `RESULT` 22 (host) | g, ranking {slot, score i32} x n | 3+5n |
| `C_START` 10 | g, challenge id (len u8 + <=96), contest u8, n u8, slots[n] | <=110 |
| `C_OPTOUT` 11 / `C_LEAVE` 14 | g | 2 |
| `C_ATTEMPT` 12 | g, nCriteria u8, nIdx u8, criteria[20 x c], indexes[4 x i] | 4+20c+4i; typically ~100-200 |
| `C_SLAM` 13 | g, target i32 | 6 |
| `C_STATE` 23 (host) | g, rev u16, progress snapshot (see 2.6) | ~10 + 8 per criterion |

Fragmentation: only needed if a body > 255 B or a datagram > ~1400 B. In layer A only `C_ATTEMPT` worst case (~1.55 KB)
and a future native `placement` stream exceed it. Rule: a record may carry `u8 frag_idx, u8 frag_count` (same as
`remote_cosmetics.c` parts) and the reliable layer delivers fragments in order; the reassembler caps at 4 fragments.
Do not build it before a message actually needs it (stage 3).

### 2.4 Reliability layer (module `features/online/reliable.c`, used by throwdowns/coop only)

Keep it tiny; pose, voice, chat, cosmetics, objects stay as they are (loss-tolerant, newest wins).

- **Per peer send queue**: reliable record batches kept until acked. Retransmit timer: first retry 150 ms, then
  x1.5 up to 1 s; after 8 tries (~6 s) or 10 s without any datagram from the peer: peer declared `lost` -> synthesized `LEAVE`.
- **Receiver**: delivers records strictly in `tx_seq` order per sender; buffers out-of-order up to 32 datagrams; drops
  duplicates (`seq <= delivered`). Gives exactly-once, ordered delivery per sender. Cross-sender ordering is not
  guaranteed and not needed: host sequencing resolves it (ROW/ATTEMPT are ordered per player and applied by the host).
- **Idempotent bodies anyway**: use absolute values (`score`, `turn`, snapshot state) rather than deltas wherever the
  game allows; the only add-type message is `ROW add`, which has an absolute `turn_end` value to reconcile.
- **Snapshots as the safety net**: host sends `STATE` reliably on every phase/turn change and unreliably every 1 s
  while a game runs (also covers a client that just recovered from a reset). Client rule: snapshot wins over local belief.
- **Bandwidth**: relay limit `PEER_PPS=200`, `PEER_BPS=400_000` (`backend/config.go`) is shared with pose at 20 Hz and voice
  (up to 32 KB/s). Throwdown traffic is < 20 pkt/s and < 2 KB/s even in Jam at 4 Hz x 8 players; acks and retransmits
  stay negligible. If voice + pose already saturates `PEER_BPS`, reliable packets could be dropped by the relay (silently,
  `p.allow`): keep ack/retry traffic prioritized in the client (send throwdown datagrams before voice in the tick) and
  measure on console.
- Single reader constraint: `online_recv` has one consumer, the loop in `pose_sync_tick` (it dispatches on `buf[0]`), so add
  `'T'` there, and also in the `!sync_on()` branch (the chat already does that).
- Threads: records are queued from game thread (hooks of `client_tick`); `online_send` is already callable from any thread.
  Retransmit timer ticks in `client_tick`.

### 2.5 Time

Needed for Jam duration, turn deadlines. No synchronized clock. Use host-relative durations: the host sends `START`
with `t0` and every deadline as *remaining ms at send time*; a client adds half the measured RTT. RTT measured with the
relay's PING (type 6, echoed) or with `ack` timing. Local timers decide only the display; the host decides the end
(`RESULT` or `TURN_BEGIN` for next player). Tolerance: +-300 ms is enough for a trick contest.

### 2.6 State machines (host = leader, game id g)

Common lobby phases (all modes): `IDLE -> OFFERED (OFFER repeated 10 s and on new member) -> LOBBY (members join) ->
STARTED (START, order fixed) -> RUNNING -> RESULTS -> IDLE`. Guards: only the leader sends OFFER/START/CLOSE; a guest
accepts only when `msg.src_slot == leader_slot` for host records; a player may be in one game only; a restricted drop
checks the `invite` list. A guest that is busy/in a different map answers `LEAVE` (as `challenge_optout`).
The map must match the leader's (existing `session_map` makes everyone follow the host map; the drop is shown only to
players in the same world, as `ThrowdownRelayInput.world` does).

**Jam** (simultaneous, score race)
- `RUNNING`: each client sends `SCORE` (unreliable, 4 Hz, last value wins) from its own scoring; host keeps `best`, shows
  live leaderboard from received scores, includes them in the 1 Hz `STATE`.
- End: host timer expires -> host broadcasts `END` (`STATE phase=RESULTS`) reliably; each client answers one reliable
  `ROW set` with its final score (value in the final `SCORE` is not trusted: it may be lost). Host waits <= 2 s for all
  finals (falls back to last seen score), then sends `RESULT` (ranking).
- Leave mid-game: the player is dropped from ranking list marked `out`. Others continue. Host alone -> `RESULT` immediately.

**Spot Battle** (turn-based at a spot, rounds)
- Settings: players, rounds, turn timer. `START.order` fixes the turn order (leader first, then ascending slot).
- Loop: host `TURN_BEGIN(turn k, slot, deadline)` -> active player plays and sends `ROW` events (absolute-valued when
  possible) then `TURN_END(k, final)` -> host accepts `TURN_END` only from the active slot and for turn k, adds the value
  to that player's total, broadcasts `STATE`, then `TURN_BEGIN(k+1)`. After `rounds * n` turns: `RESULT`.
- Timeout: deadline +2 s without `TURN_END` -> host ends the turn with the last known `ROW` value (as ReSkate's
  timer_failed). Departure of the active or any player: remaining turns of that player are skipped with 0 (ReSkate:
  "ended turn in Spot Battle").
- Non-active players are shown as idle/hidden at the client (ReSkate `throwdown_relay_hides`) -- display feature, later.

**S.K.A.T.E.** (set/follow)
- State: `setter`, `set_trick[28]`, `followers` (queue of the other alive players), `letters[player]`, `eliminated`.
- `TURN_BEGIN(turn k, setter)`: setter performs a trick -> `ATTEMPT(k, landed, trick)`. If `landed == 0`: host passes
  setter role to the next alive player (the set was lost; no letter for a failed set, to confirm against the native rule
  in `skate_trick_rule.cpp`). If landed: host stores `set_trick`, broadcasts `STATE` (with the trick record, so followers
  can show what to copy), then for each follower in order: `TURN_BEGIN(k', follower, kind=follow)` -> `ATTEMPT(k',
  landed, trick)`; a miss gives a letter; 5 letters (S-K-A-T-E) eliminates. After the last follower the setter role passes.
  Last alive player wins -> `RESULT`.
- The trick judgment stays local to the performing client (the game decides "landed" and what trick); `trick[28]` is
  informational and used so the others see the set trick; do not decode it host-side.
- Timeout (turn timer) = miss; departure = a miss until eliminated, setter's departure loses the set (ReSkate's
  `resolve_quit_turn`).
- Attempt ordering across clients: host serialises by turn number; an `ATTEMPT` for turn != current is ignored (the
  reliable layer already delivers it once; no `attempt_wait_ms` needed).

**Co-op challenge** (shared progress; max 4 players, party/nearby limits optional)
- Start: leader (in-world, challenge picked in its own local_challenges) sends `C_START(challenge id, contest, order)`.
  Guests who can (busy=false, same world, party filter, invites on) start the same challenge locally and reply nothing;
  others `C_OPTOUT` (rate limited per leader 1/5 s). The leader waits until all answered or 5 s, then sends `STATE`
  with the real participants. Challenge IDs resolve through each client's own `challenges.json` (same catalog, same plugin
  version -> add a `catalog_hash` u32 in `C_START`; mismatch = optout).
- Running: each player's game computes its own criteria; on each finished attempt it sends `C_ATTEMPT` (criteria +
  indexes, bit-exact as ReSkate) and `C_SLAM` events. The host merges into **shared progress** = per criterion
  a monotonic value (max of `progress` contributed by any player, or sum, depending on the criterion; this needs the
  criterion semantics, not yet read from ReSkate's coop notes) and sends `C_STATE` (rev, snapshot). Each client applies the
  snapshot *to its local challenge runtime* (the one that already saves `challenge_progress`) so everyone completes at
  the same moment.
- Completion/end: host sends `RESULT` (success + completion time + per player contribution); each client finishes
  locally and records the challenge through its own offline pipeline (rewards stay local, nothing from the server).
- Leave: `C_LEAVE`; the others continue unless the challenge requires all (contest = individual scores).
- Unknown today: how the PS4 local challenge runtime accepts "foreign" attempts (ReSkate feeds remote
  `AttemptFinishedForCriteria` into the local copy as virtual players). Step 3b is itself not done (blocked on 1.30,
  1.29 status: see `progression_challenge_*` notes). Co-op therefore waits for stage 4.

## 3. Backend (`backend/relay.go`)

Decision: **keep the relay dumb.** It is already a star with trusted source slot, 1500 B cap, per-peer token buckets,
ordered per-peer socket. No new relay datagram types are required for stages 1-3, all of this fits in `DATA`. Reasons:
reliability and game rules need no server memory, and the plugin cannot trust a relay game logic that is not in the
game binary version anyway; adding rules to the Go server makes protocol upgrades need a server deploy.

Small changes worth doing (none blocks stage 1):
1. **Stable identity** (recommended, small): expose the account id of each slot (members JSON already has account names;
   add `account_id` to `OnlineMember` and to `EVENT joined`) so a game can reject a different account that reuses a
   slot. Today `(slot, epoch)` freezing in 2.2 is enough; account id would remove a corner case and enable results
   attribution to accounts.
2. **Rate limit headroom** (measure first): `PEER_PPS=200` / `PEER_BPS=400000` per peer. Check logs from a real session with
   voice on; if throwdown reliable traffic gets dropped, raise `PEER_PPS` or give DATA `0xA5/3` with a "priority"
   flag. Not before measuring.
3. **Optional later, not for the relay**: HTTP `POST /v1/sessions/{id}/results` to keep a throwdown history/leaderboard
   (website, Discord). Pure feature; the relay is untouched. Needs signature issues (clients lie), so mark as "reported".
4. Not recommended: server-side timers/rules, host migration in the relay, relay-side fragmentation, relay-side acks.
   (The only useful server hint is `EVENT left` which already exists: use it to synthesize `LEAVE`, faster than the 10 s timeout.)

## 4. Staged plan with console test points

Rule from CLAUDE.md applies: each stage is tested on the console by the user before the next; this document asserts none of it.

**Stage 0 (precondition, no networking).** Check what runs offline: do the S.K.A.T.E./Spot Battle/Jam entries in the
throwdown menu exist and start on the 1.29 PS4 (triage note says unverified)? Decide layer A only (own overlay UI) or A+B.
Test: user starts each mode offline and reports. If throwdowns do not exist offline, layer A drives an own overlay
(`features/overlay/ui.cpp`) with scoring read from the game's trick score.

**Stage 1. Reliable channel.** `reliable.c` + `'T'` dispatch in `pose_sync_tick` + a debug command that sends N numbered
reliable messages and 1 unreliable ping. Add a loss/reorder simulator in the config (RS_CONFIG, hardcoded options per
the project memory) to force 20 % loss and duplicates.
Test points (2 consoles, or console + PC test client in `backend/` e2e): 1000 messages arrive exactly once and in order at
20 % loss; log retries, RTT, lost-peer detection when a console is unplugged; check relay `PEER_PPS` drops under pose+voice.

**Stage 2. Lobby layer (no gameplay).** `OFFER/JOIN/LEAVE/START/CLOSE`, game id, leader. An overlay list of drops
("Alice's Jam, 2/6"), join/leave, start, with names from `online_slot_name`.
Test: offer visible to the second console within 1 s, join/leave/start reflected on both, leader leaves = CLOSE, kill the
second console mid-lobby = removed after timeout/EVENT left.

**Stage 3. Jam.** `SCORE` unreliable 4 Hz, host timer, `RESULT`, final-score handshake. Smallest mode: one number and
a timer. Test: two consoles score in parallel, results identical on both; one disconnects mid-game; high loss.
Log "read in log" versus "deduced" in the test summary (project rule).

**Stage 4. Spot Battle.** `TURN_BEGIN/ROW/TURN_END/STATE`, deadline handling, skipped turns. Test: 2 then 3 players, full
rounds, timer expiry, active player leaving, late `TURN_END` (the same turn ignored).

**Stage 5. S.K.A.T.E.** `ATTEMPT` with the trick record, letters, elimination, setter rotation. Needs the game's own
detection of "landed" and trick identity (hook not yet identified). Test: 2 players full game to elimination; setter fails;
follower timeout; departure of setter.

**Stage 6. Co-op challenges.** Depends on challenges (step 3b) working locally and on a way to feed remote
`AttemptFinishedForCriteria` into the local runtime (re-read ReSkate `coop-challenges-mp.md`, which is not in this tree, and
`local_challenge_runtime.cpp`). `C_START/C_ATTEMPT/C_SLAM/C_STATE/RESULT`. Test: two party members, one challenge, shared
completion at the same time on both; decline when busy; leave mid-challenge.

**Stage 7 (optional).** Layer B: native flag/UI/replay on a local copy, results upload to the web backend.

## 5. Open questions (to settle before coding)

1. Native throwdown availability/behavior on PS4 offline (stage 0).
2. Whether to keep Steam-ID-like stable identity beyond the `(slot, epoch)` rule (needs account_id in members).
3. Co-op criterion merge semantics (max vs sum) and how the local runtime ingests remote attempts.
4. How the per-player score is read in a Jam (existing `progression` code vs a new hook; addresses must come from IDA with
   a `notes/re/` card, never invented).
5. Measured actual size of ReSkate `placement`/`settings` streams (only needed for layer B; layer A needs none).
