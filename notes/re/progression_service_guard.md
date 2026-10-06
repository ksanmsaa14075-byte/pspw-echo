# progression_service_guard

- Reference: `addr::progression_service_guard::dispatch` (PC RVA `0x329f30`), `progression_call` (`0x85858f`,
  inside `addr::profile::send_contract` `0x858250`), `progression_caller_return` (`0x8585a0`).
- ReSkate: `Extension/Progression/progression_service_guard.cpp`.
- PC behavior: when the play-event send path calls the progression dispatch with a **null** service
  (offline), skip the call instead of crashing.
- PS4 dispatch address: **not identified**.
- Confidence: `à vérifier`.

## Related PS4 function (identified, but NOT the dispatch)

`rs_amp_send_immediate_play_event` @ `0x03ca48d0` (was `FUN_03ca48d0`). Renamed in Ghidra and commented.

- First 16 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` (generic prologue, 25 470 hits).
- First 32 bytes (unique in text): `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec 58 02 00 00 4c 8b 35 15 67 d7 08 4c 89 8d 80 fd`
- Single caller: `FUN_02daf750` (call at `0x02dafa8b`).

Proof (decompile + string xrefs):
- `"Failed to get amp user manager to send play event"`, `"Amp user manager not logged in to send play event"`.
- `FUN_03ca3a20(&svc, *(this+8))` gets the progression service. If null: `"Failed to get progression service"`
  (string `0x0ae94dcc`, xref `0x03ca506a`) → error callback `FUN_03cc8ed0`, **no crash**.
- `"sendImmediatePlayEvent called with empty eventId"` (`0x0ae94dee`, xref `0x03ca517e`).
- Builds `dingo.services.progression.game.v1.SendPlayEventsRequest` / `SendPlayEventRequest`.

This is the AMP gRPC client layer. The PC dispatch is a game-level call `(service, events, context)` on
a looked-up service. On PS4 this layer already checks for null. It is still unknown whether the PS4
game-level send path has an unguarded call like PC.

## What is missing

- The PS4 equivalent of `profile::send_contract` (game play-event history manager). The caller
  `FUN_02daf750` is the first lead.
- The progression dispatch call site in it, and whether its service pointer can be null offline.
- If the console test shows no crash after spawn, this guard may simply not be needed on PS4.
