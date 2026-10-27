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
