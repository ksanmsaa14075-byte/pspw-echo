# Challenge begin / end requests (Update 1.29)

- Reference: `addr::profile::challenge_begin_contract` (PC RVA `0x7ab040`), `addr::profile::challenge_end_contract`
  (PC RVA `0x7ab290`).
- ReSkate: `Extension/Progression/local_challenge_runtime.cpp` (`challenge_begin_hook`, `challenge_end_hook`,
  `challenge_request`): answer locally, save `challenge_progress` / `challenge_receipts`, deliver the callback on the
  client update thread.
- Method: PC strings → same strings in the eboot → their only users. IDA ea = module offset + `0x400000`.

## Anchors

PC begin and end both load `"Couldn't get RealmAmpHub"` (`0x1460dbf18`) and `"Couldn't get DingoAmpChallengesV2Manager"`
(`0x1460dbf38`) with error code `0xc5365a61` (objdump: begin `0x1407ab081`/`0x1407ab0d6`, end `0x1407ab380`/`0x1407ab3d3`).
In the 1.29 eboot the same strings (`0xa5641dc`, `0xa5641f5`) each have exactly 2 users, the two functions below. Both
pass `3308673633` (= `0xc5365a61`) to the error constructor `0x2561d70`.

## rs_challenge_begin — IDA `0x2440980`, offset `0x2040980` — confidence `sûr`

- 32 bytes (unique at 32, not at 24): `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec c8 00 00 00 48 8b 05 95 50 e0 09 48 89 8d 10 ff`.
- Size `0x606` (smaller of the two, like PC begin `0x250` vs end). 5 arguments, System V:
  `rdi = out` (request reference, written 0 on failure), `rsi = id`, `rdx = player`, `rcx = values`, `r8 = callback`
  (PC: `rcx, rdx, r8, r9`, stack). Returns `out`.
- Body: context from TLS; if its hash (`[ctx + [0xc9fef48]]`) is `0xbf0f9789` the hub is `backend_services`
  (`0xcaa09c8`), if `0x98bdf455` it is `[0xca30e98]`; else error "RealmAmpHub". Then `0x23db2e0(hub)` → challenge
  manager, else error "DingoAmpChallengesV2Manager". On error: builds the error, calls the callback (`[*r8]` vtable
  `+0x40`, or `+0x30` path), `*out = 0`.
- 6 callers: `0x2440f90`, `0x2440fb0` (thunks) and `0x29b6100`, `0x29b6170`, `0x29b61e0`, `0x29b6250` (Flow adapters).

## rs_challenge_end — IDA `0x2440fd0`, offset `0x2040fd0` — confidence `sûr`

- 32 bytes (unique at 32): `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 e4 e0 48 81 ec 40 01 00 00 48 8b 05 41 4a e0 09 48`.
- Size `0xea7`, iterates the participant array (`{player, goals[]}` 16-byte entries, ReSkate). Same 5 arguments.
- 6 callers: `0x2441e80`, `0x2441ea0` and `0x29b62c0`, `0x29b6330`, `0x29b63a0`, `0x29b6410`.

Version notes: same arguments and error strings as PC 0.32.2; the 1.25 addresses were never located.

## Port step 1: `log_challenges=1` (2026-10-13, not tested)

Detour on both (displaced: begin 20 bytes, end 17 bytes incl. `and rsp,-0x20`, no RIP-relative operand), call the
original, then log id, player, values, callback, the returned request reference and the caller. Nothing is changed.
Purpose: see whether the game asks for challenges offline, with which ids, and whether the native call fails.

### Run (CI build of 9a8251e, 2026-10-13) — console log

Read in the log: both sites `bytes OK (32)`, both detours installed (20 / 17 bytes displaced); **no `challenge begin` or
`challenge end` line** up to +488 s. User photo of the pause map: no challenge icon; Brickswich, Hedgemont and Market Mile
locked (Brickswich tooltip "En chantier – Activités palpitantes en cours de préparation !"), Gullcrest Village open.

Deduced: offline the native challenge catalog stays empty (on retail it comes from the backend), so nothing asks to begin a
challenge. ReSkate fills the catalog itself from its PC content cache (`content_cache::catalogs().challenges`) before any
begin/end. Next: catalog source and the native catalog functions (`challenge_insert`, `index_insert`, `dispatch`, model
types in `addr::local_challenge`), not located on PS4 yet.

## Port step 2: local answers (`local_challenges=1`, 2026-10-17, not tested) — natives `probable`

Natives seen in `rs_challenge_begin` / `rs_challenge_end` (1.29, IDA ea, offset = ea - `0x400000`), renamed in IDA:

| Name | IDA ea | Role (from the decompiled natives) |
|---|---|---|
| `rs_challenge_request_create` | `0x2200530` | `(out, allocator)`: allocates the request reference the natives return in `*out`; called with `*(hub+8)`, hub = `backend_services` |
| `rs_challenge_delegate_manager` | `0x2482620` | std::function manager of the begin callback: `(dst, src, op)`, op 1 copy, 2 move, 0 destroy; value = VM delegate pointer, bit 0 = boxed 16-byte copy |
| `rs_challenge_begin_invoke` | `0x2482720` | invoker `(Error *, Storage *)`: moves the error message out, then the delegate's `type+0x40` (or `+0x48` path) |
| `rs_challenge_end_invoke` | `0x2482c80` | invoker `(Error *, Storage{delegate, CString[] players} *)`: delegate called with `(&error, &storage[1])` (PC `challenge_end_invoke_contract`) |
| `rs_error_construct` | `0x2561d70` | `(Error *, code, message)`, used with `0xc5365a61` by both natives (PC `construct_error`) |

The end native uses its own manager `0x2482980` for `{delegate, players}`; the delegate part has the same tagged format,
so the plugin copies only the delegate with `0x2482620` and supplies the players array itself.

Plugin: for an id of the local catalog (`challenges.json`, `available`), the hook copies the callback, returns a request
reference from `rs_challenge_request_create` (the VM keeps it: ReSkate notes `SendEndAmpEvent` checks it), and queues
the request. The client tick saves (`challenge_progress` attempt + 1 on begin; on end the local player's goals merged into
`challenge_goals` and a `challenge_receipts` row), then runs the invoker with success (or a `0xc5365a61` error) and
destroys its callback copy. End needs a begin in this session (ReSkate `r.attempts`).
Not ported: virtual co-op leavers, the selected challenge progress refresh after an end.

## Completion delivery (2026-10-23, not tested on console)

Report (a tester, 2026-10-23): after a challenge ends, every challenge disappears from the map; holding square to end one
early crashes. ReSkate `deliver_local_challenge_completion`: `EndChallengeV2Callback` (graph key `0x388b3076`, layout
`{64, 72, 46, 123, 7, 0, 1, 327689, 1441792, 66560}`) sends `OnAmpActivityEndRecieved_Global` with the participant's EID,
and the native sender (PC `0x1406de170`) rejects the empty EID: the game is never told the activity ended. The plugin
dispatches the graph's event itself (`deliver_challenge_completion`, expression hooks, pc 0) to `[owner+0x18]` with the
existing dispatch site. No new eboot address: the event type (hash `0x24eed77c`, size 16, GUID `24c25bb4…`) is game data
(not found in the eboot, as expected for a script event), checked at run time. Log line: `local challenge end '…':
completion delivered` or `BLOCKED at <stage>`. Deduced, not proven: the missing event is why the markers vanish.
Also: `hydrate_challenges` now re-checks its first entry, in case the game empties the map in place (same buckets).
The early-end crash: see the next section.

## Crash at the end / quit of a challenge: messaging request (2026-10-23) — confidence `probable`

Log (console, 2026-10-23, a challenge stopped): `signal 11 addr 0x0 rip e+0x3386ae`, calls `e+0x2046bb4 e+0x25b7340
e+0x1341576 p+… e+0x5927377` (IDA = e + `0x400000`). Chain: UI expression publish (`rs_menu_expression_publish`
`0x5d270a0`) → `sub_1741070` → `sub_29B7310` → `rs_challenge_messages_request` (`0x24464f0`) → `rs_messaging_get_messages`
(`0x737c50`, builds `"amp.services.messaging.game.v1.GetMessagesRequest"`) → `mov rax, [r12]` with r12 = 0 at `0x7386ae`
(the request's transport, absent offline).

`rs_challenge_messages_request(out, a2, a3)`: when `qword_CAA09C8` is 0 or `rs_service_messaging_v1` (`0x23ddd80`, looks
up `"messaging_v1"`) returns 0 it writes `*out = 0` and returns `out`. Its five callers (`sub_2446D30`, `sub_29B72A0`,
`sub_29B7310`, `sub_29B7380`, `sub_29B7420`) store that reference and release the previous one: 0 is handled.
Patch (site `challenge_messages_request`, `addr.h` `0x20464f0`, 32 bytes checked, key `local_challenges`): the function
start becomes `mov qword [rdi], 0; mov rax, rdi; ret`, i.e. always the "no service" answer. No ReSkate counterpart (the PC
build has a working transport and EA's server refuses the request).
