# rs_challenge_available (Update 1.29)

- Reference: `addr::profile::challenge_available_contract` (PC RVA `0x80a200`), ReSkate
  `Extension/Progression/local_challenge_runtime.cpp` `challenge_available_hook` (installed in
  `Extension/Profile/local_profile_runtime.cpp`).
- IDA ea `0x24bf8a0`, offset `0x20bf8a0`, renamed `rs_challenge_available`. Confidence: `probable`.

## Proof

PC (objdump): context from TLS → hub (hash `0xbf0f9789` → backend services, `0x98be5555` → other), service map lookup at
`hub+0x470/0x478` with the key `"challenges_v2_v2"` (`0x146074928`), then a tail call `0x140350a20(service, value)`;
returns `false` when the hub or the service is missing.

PS4 1.29 (Hex-Rays): `sub_24BF8A0(char **id)`, size `0xa9`: same TLS context, same two hashes (`-1089497207` =
`0xbf0f9789` → `qword_CAA09C8` backend_services, `-1732356779` → `qword_CA30E98`), then `sub_23DB2E0(hub)` (the service
lookup also used by `rs_challenge_begin` / `rs_challenge_end`, renamed `rs_challenge_service_lookup`), then
`sub_336CB00(service, id)` (bool, hashes `strlen(*id)` bytes). The PC inlines the lookup, the PS4 calls it. Callers: two
script adapters `0x2b50890` (`**a2 = available(*a3)`) and `0x2b508b0` (`*a2 = available(a1)`).

## Bytes

32 expected (the site table holds 32): `55 48 89 e5 53 50 48 89 fb 66 66 66 64 48 8b 04 25 00 00 00 00 80 b8 78 fb ff ff
00 48 89 c1 74`. Not unique at 32 (84 hits, a common TLS prologue) nor 40 (2), unique from 48 bytes; the plugin checks
them at the fixed offset only.

Detour: 21 bytes displaced (`push rbp; mov rbp,rsp; push rbx; push rax; mov rbx,rdi; mov rax,fs:0`), no RIP operand.

## Why

Console log 2026-10-27 (0.1.0, `log_challenges=1`): `challenge select` for `Plot-014-Line-02` and
`S05-MPR-Session-001`, no `challenge begin` / `challenge end` line at all, and after the second the pause menu would not
open (user). Deduced, not proven: offline the service is missing, available returns false, the activity never asks to
begin and its end flow waits for a request that never comes.

## Plugin

`challenge_available_hook` (`local_challenges`): a local catalog challenge (`available` in `challenges.json`) → `1`,
else the original. Logs the first 32 answers: `challenge available '<id>': local|native, returned N`. ReSkate's
`hidden_challenges` switch is not ported.

## Console 2026-10-27 (build of bc340a3): not enough

`challenge available '<id>': local, returned 1` for the map's list, then `challenge select 'S05-MPR-Session-001'` twice,
still no `challenge begin` / `challenge end`; at the end the game stayed in the challenge (no pause menu, no marker
left on the map).

## The start requests inline the check — confidence `probable`

ReSkate `native_throwdowns.h`: the client side of a solo start, `challenge_start_request` (PC `0x7f3dd0`,
`(coordinator unused, String *SeriesId, String *Id, bool contest)`), sends `RequestStartSoloChallenge`
`{Id, payload, SeriesId, available (its own 0x80a200 check), contest}`; the server realm's `StartChallenge` runs the
begin request.

PS4 1.29: the only other users of `sub_336CB00` are `sub_24DF510` and `sub_24DF9E0` (renamed
`rs_challenge_start_request_a` / `_b`, same code, size `0x1fb`), both `(_, char **SeriesId, char **Id, bool contest)`
with the availability check of `rs_challenge_available` **inlined**, then `{Id, "", SeriesId, available, contest}` sent
with `sub_24DF710` to `qword_CA64860` (a) or `qword_CA64898` (b). Their caller `sub_24DFBE0`
(`rs_flow_challenge_start_request`) picks one on a flag read by `sub_2C0EAD0`. So the hook on `rs_challenge_available`
never sees the start: offline `available` is sent false.

Every "no service" path jumps to `xor ebx, ebx` (`31 db`, IDA `0x24df5d2` / `0x24dfaa2`); the service path does
`mov ebx, eax` and jumps past it. `ebx` is only read as `mov byte [rbp-38h], bl` (the request's `available`).

Patch (`local_challenges`): `31 db` → `b3 01` (`mov bl, 1`). Sites `challenge_start_unavailable_a|b` (offsets
`0x20df5b8` / `0x20dfa88`, 32 bytes checked, the instruction at +26): `48 c7 80 70 fb ff ff 00 00 00 00 48 8b 80 70 fb
ff ff 89 5d a4 48 85 c0 75 8c 31 db 4c 8d 6d c0` (no RIP-relative byte, identical in both). Every challenge the client
starts is then sent as available, not only the local catalog's (offline there is no other source). Not tested.

## Console 2026-10-27 (build of 4ed86a8): still no begin

Both patches applied (`read back matches`), the label shows the kind ("Session"), but `challenge select` is still not
followed by any `challenge begin` / `challenge end`; at the end "récupération" takes long and the game stays in the
challenge.

## Server side of the start (IDA, 2026-10-27) — confidence `à vérifier`

`sub_24DEAB0` (server realm only: context hash `0x98be5555`) subscribes `sub_250A850` to the `qword_CA64860` event
and `sub_250AB80` to `qword_CA64898`. `sub_250A850`: if `DingoActivitySettings` (`rs_DingoActivitySettings_type`)
byte `+135` is set → `sub_24DFCE0(...)`, else `sub_2C0E6D0(coordinator, series, participants, id, 1, group, host,
available = [ev+24], contest = [ev+25])`, the PC `StartChallenge` thunk's signature (`native_throwdowns.h`
`start_challenge`).

Logging hooks (`log_challenges`, pass-through): `challenge_start_request_a|b` (`0x20df510` / `0x20df9e0`, 17 bytes
displaced), `challenge_start_server` (`0x280e6d0`, 20), `challenge_start_server_alt` (`0x20dfce0`, 20). Purpose: see
which step of request → event → StartChallenge → begin is missing offline.

## Console 2026-10-27 (build of 765f73e): the service exists offline

`challenge start request b: 'S05-MPR-Session-001' series 'Session' contest 0`, then `StartChallenge (server): …
coop 0 group 0x0 host 3 available 0 contest 0`, still no begin. `rs_challenge_start_event_b` (`0x250ab80`) passes
`[ev+24]` as available, and the request writes it at that place: the client sent 0. So the hub and the challenges
service are found offline and the request took the `sub_336CB00` path, not the patched "no service" one (deduced).

`sub_336CB00` renamed `rs_challenge_service_has` (`(service, char **id)` → bool: `[service+0x1c8]`, murmur-like hash of
the id, lookup in the service's map): its only callers are `rs_challenge_available` and the two start requests.
Hook (`local_challenges`, site `challenge_service_has`, offset `0x2f6cb00`, 17 bytes displaced, no RIP use;
32 checked: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 28 4c 8b 05 18 8f ed 08 49 8b 00 48 89 45 d0 48`):
a local catalog id → 1, else the original. Not tested.
