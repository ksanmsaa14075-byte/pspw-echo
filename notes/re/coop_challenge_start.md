# StartChallenge with participants / coop = 1, guest-side start request - confidence `probable`

IDA `eboot_129.i64`, 2026-10-28. Offset = IDA - `0x400000`. SysV ABI. PC: `start_challenge_hook` (`throwdown_lab.cpp`), `start_challenge` `0x593d2b0`, `array_append_u32` `0x67c920`, `challenge_start_request` `0x7f3dd0`.

## Found

- `rs_challenge_start_server` IDA `0x2c0e6d0` (offset `0x2a0e6d0`; already hooked log-only by the plugin; see `progression_challenge_requests.md`). Re-read: it is a script-method thunk, the 9 arguments are forwarded unchanged to the vtable method
  (`v23(&v37, a2, a3, a4, a5, a6, a7, a8, a9)`, else the boxed form `v44[] = {&v37, a2, a3, a4, &a5, &a6, &a7, &a8, &a9}`; participants are **not** copied before the hook point). So a detour that modifies the array before calling the original is seen by the script. SysV order:
  `rdi coordinator, rsi series (String*), rdx participants (u32Array*, i.e. pointer to the field that holds `data*`), rcx id (String*), r8b coop, r9 group (u64), stack: host u32, available u8, contest u8` (log line `coop 0 group 0x0 host 3` already matches).
  Hook behaviour for co-op = ReSkate: append ids, set `coop = 1`, `available = 1`, call the original. `coop` is a `uint8` (`a5`).
- Guest-side start: `rs_challenge_start_request_a` IDA `0x24df510` (offset `0x20df510`) `(xmm0 ignored, rdi ignored, rsi = String* series, rdx = String* id, cl = contest)`: builds a `{series, id, available | contest<<8}` payload, sends the typed start event via `sub_24df710(&qword_CA64860, payload)` (typed sender, route default). Same call as ReSkate `Job::Kind::challenge_start` `Start(0, &series, &id, contest)`. Strings: see `coop_event_type_construct.md` section 4. Variant `_b` `0x24df9e0` (`(…, rdx, rcx)` same shape, picked by `rs_flow_challenge_start_request`). Never called by the plugin yet: first call must be a console test.

## Not found as a function: `array_append_u32`

- No standalone append for `u32Array` was found (candidate scans by `[r-4]`, `[r-8]`, `btr 1Fh` give hundreds of identical template instances; none identified as the u32 one without more context). Do not guess.
- What the plugin needs is small and safe to write itself with known addresses: layout `data*` ; `data-8` capacity, `data-4` count (bit 31 flag). Append: if `count < capacity` write at `data[count]`, `count++`; else build a new block with `rs_allocate(A, 8 + 2*cap*4, 8, flags)` (`coop_event_type_construct.md` section 2), copy, set `capacity`/`count`, store `block + 8` into `*participants`, and **leak** the old block (do not free it: its allocator is unknown; a few bytes per start). If the array is the shared empty array (`data-8` capacity 0 / sentinel), the first branch must be the allocate one.
- `participants_changed` (PC `0x810e30`): still not found (see `throwdowns_participants.md`); not needed to *start*, the script derives the participants from the array. Whether the server accepts an id with no native player (virtual `0x300 + slot`) is **unknown**: `find_player_by_id` returns null for it (UI/EID lookups need the `remember_player`-style hooks, see `coop_sender_attribution.md`). Needs T2 on console.

## Evidence limits

Nothing here can be proven without a run with `coop = 1`. Strings `DingoActivityType_CoopChallenge`, `IsCoop`, `EnableCoopChallengeInteractables`, `EnableCoopChallengeSyncTimer` and the `DingoNetworkedEventTarget_{AllPlayers,SpecificPlayer,NearbyPlayers,PartyPlayers,SameActivityPlayers,ServerOnly}` enum names (data, no code xref, `0xa583065..0xa583130`; order suggests `ServerOnly = 5` = ReSkate route 5) exist in the eboot: the native co-op machinery shipped.
