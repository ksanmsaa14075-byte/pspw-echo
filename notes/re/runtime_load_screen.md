# runtime: load screen object (PC RimeLoadScreen)

Context: after `enable_chunks` (runs 435, 435b) Root + Isle_Of_Grom reaches client state 13, but the skate. logo and a
loading panel stay on screen ("Configuration..." once, run 435). PC reference: `addr::loading_screen::screen_vtable`
`0x65a75f0` (`Engine/Game/Build/20260929/loading_screen.h`), `level_loading::loading_screen_select_contract` `0x43d3d00`.
Found on 2026-10-10, static only. Nothing here is tested on the console.

## How it was found

- PS4 has no `RimeLoadScreen` class name string; the exit reason enum names (`RimeLoadScreenExitReason_LevelLoaded`,
  `_ExitFromScreen`, `_ExitFromEntity`, `0x0b072604..`) are only referenced by reflection data.
- PC vtable `0x1465a75f0` read from `Skate.exe` (18 slots, `+0x00..+0x88`). Slot `+0x68` = `0x1443d3d70` writes the FourCC
  `0x61616576` (`mov dword [r9], 0x61616576`).
- Byte search of `76 65 61 61` in `input/eboot.bin`: `0x0858fa61` and `0x0858fac1`, both `mov dword [rcx], 0x61616576`.
  `0x0858fa90` has the same body as PC `0x1443d3d70` (fields `+0x40`, `+0x48`, `+0x80`, list `+0x18/+0x20`, last entry
  `[-0x58] == 2`, `+0x10 == 1`, `+0x8d`) — it is the copy reached through the secondary base (`this` = object + 8).

## Load screen object — confidence `probable`

- `rs_load_screen_ctor` `0x0858e050` (only caller `FUN_02cd1b80` at `0x02cd24ac`, which stores the object at `[rbx+0x20]`):
  `lea rax,[0x0c8a7d58] ; lea rcx,[0x0c8a7df0] ; mov [rdi],rax ; mov [rdi+8],rcx` (`0x0858e05b..0x0858e077`).
  Primary vtable **`0x0c8a7d58`**, secondary (object + 8) `0x0c8a7df0`. Context at `+0xb0`, `+0x68 = 0xd258eefc`,
  `+0x88 = 0x888264fd` (default reason), `+0x40` = config (its `+0x3c` read), ends with `this->vtable[+0x40]()`.
- Primary vtable slot `+0x28` (`0x0c8a7d80`) = `0x0858f950`: `exit(reason, immediate)`: if the last info entry state is 2,
  store the reason at `+0x88`; immediate → `rs_load_screen_exit`, else start the fade (`+0x96 = 1`, rate `+0xac`).
- `rs_load_screen_update` `0x0858e3c0`: state `+0x18` (5 → 6 then exit; 3 = shown), info entries vector `[+0x20, +0x28)`
  (stride `0x58`, entry state at `+0`, 2 = shown, 3 = done, 4 = unloading), fade `+0xa4` toward `+0xa8`, exit when the fade
  reaches 0 and the last entry is in state 2.
- `rs_load_screen_exit` `0x085908c0`: releases `+0x70`, `+0x78`, `+0x10`, sets the last entry state to 3 and posts a message
  (vtable `0x0c8b68d0`) with the reason `+0x88` on the context bus.

Not found yet: who calls slot `+0x28` (the exit request) for a level load. PC exit reasons say: level loaded, from the screen
(UI), from an entity (level logic).

## Probe `probe_load_screen` (watcher, every 5 s)

Finds the object by scanning RW memory for `[q] == vtable 0x0c8a7d58 && [q+8] == 0x0c8a7df0`, then logs state `+0x18`,
info count, last info state, reason `+0x88`, config `+0x40` / `+0x3c`, `+0x70`, `+0x78`, and dumps `0xb8` bytes plus the last
info entry, each time something changes.

## User report (relaunch after run 435b, same build 435)

"Configuration..." appears about 1 to 3 minutes after state 13 and keeps spinning (no further change reported).

## Run 436 (artifact CI 436, commit a3abcae, enable_chunks=1, Isle_Of_Grom) — console log

Read in the log: state 13 at +55587 ms. Watcher +60041 ms: load screen object at `0x1006133f00`, **state `+0x18` = 1**,
1 info entry in state 2 (shown), reason `+0x88 = 0x888264fd` (default), config `+0x40` `+0x3c = 0`, `+0x70 = 0`,
`+0x78 = 0`. From the dump: `+0x8c = 30.0f`, `+0x90 = 2.78f`, `+0x94..+0x97 = 00 00 00 01` (`+0x97 = 1`), `+0x9b = 0`,
`+0xa4 = +0xa8 = 1.0f` (fully shown, no fade). No further change logged until the log was read (only one snapshot).

## Message handler — `FUN_0858fbf0` (primary vtable slot +0x00) — confidence `probable`

Category `0xa23a0e7c` (the client's level messages), by type (records in rodata, posted by the client):

| type | effect on the load screen | posted by |
|---|---|---|
| `0xde75b306` | state 1, posts `0x0c8b68f8`, slot `+0x60` (show) | `rs_client_update` `0x067609aa` |
| `0xdd8aead5` | slot `+0x50` ready ? slot `+0x58` : `+0x99 = 1` | `rs_client_update` `0x0676125f`, on entering client state 5 or 8 |
| `0xb605bf07` | state 3, copies level names (msg `+0x28`, `+0x38`) | (record `0x0af6f6c0`) |
| `0x979864bd` | state 2 (or stays 6), **exit at once** | `FUN_06766620` (client leaves level, sets `client+0x18c = 4`) |
| `0x730c65bb` | state 5 → update sets 6 and **exits** | `FUN_06763e60` (client shutdown, state 0x18) |
| cat `0x30013e18` type `0x38280789` | `+0x97 = 1` | — |

So no client level message closes the screen after a successful load: only leaving or shutting down does. The exit request
must come through the interface (object + 8, vtable `0x0c8a7df0`): slot `+0x08` = `0x0858f9c0` = exit(reason, immediate).
The manager that holds this interface (vtable `0x0c57ee28`, field `+0x60`, set by slot `+0x60` = `0x086847d0`) only ticks it
(`0x08685250`: `iface->vtable[+0x20]`, `0x08685789`: `iface->vtable[+0]`). The caller of `iface->vtable[+0x08]` is not found:
per PC, "exit from screen" (UI) or "exit from entity" (level logic).

Entering client state 13 (`rs_client_update` per-new-state table `0x0af6f87c`, entry 13 = `0x06761476`) calls
`[client+0x98]->vtable[+0x58]`, a callback list, then sends network message `0x34800b23c67d277b` through the connection
`[ctx + [0x0d2fe418]] + 0x58`. Hypothesis: the screen waits for the player spawn (client `+0x80`), which needs the skater
setup the game normally gets online ("Configuration..."). The probe now also logs client `+0x80` and the spawn phase.

## Run 437 (artifact CI 437, commit 0b22c46) — console log

Read in the log (the file still held run 436 above; not reset): state 13 at +53449 ms; watcher +60049 ms: load screen object
`0x1006134080`, **client player `+0x80 = 0x1200012e60`, spawn phase = 6**, load screen state 1, 1 info in state 2, reason
`0x888264fd`, `+0x70 = +0x78 = 0`. No change logged until the watcher stopped (10 min).

Deduced: the client spawn is done (phase 6 is the steady state, `client+0x80` set). The player-spawn hypothesis is wrong.

## Exit reasons — `0x089a7070` (hash → enum name, reflection) — confidence `sûr`

`0x61616576` → `RimeLoadScreenExitReason_LevelLoaded`, `0x888264fd` → `_ExitFromScreen`, `0xaa041e8a` → `_ExitFromEntity`
(`cmp edi, imm ; lea rax, [name]` at `0x089a7070..0x089a709f`). The default reason in the object is ExitFromScreen.

## Load screen entity (level logic) — code at `0x08555920` and `0x08555e60` (no Ghidra function) — confidence `probable`

The manager seen above is the global **`[0x0d4b78e0]`** (vtable `0x0c57ee28`; the load screen interface is at `+0x60`).
- `0x08555920` (entity start/update): posts `0xcba1ccef`, then `iface->vtable[+0x10](iface, &a, &b, &reason=0x61616576)`;
  if it returns 2 (shown) and `reason` stays LevelLoaded it fires entity events `0xd4b4f6e4` then `0x74a6e3b5`
  (`FUN_06036c10` / `[r8+0x10]` on the entity graph). Interface `+0x10` = `0x0858fa90` returns 2 and leaves LevelLoaded when
  the screen is in state 1 with its last info shown — the run 437 state.
- `0x08555e60` (entity event handler): on event `0x7c7c4365`: `[0x0d4b78e0]+0x60 → vtable[+0x08](iface, 0xaa041e8a, 0)`
  (exit from entity, not immediate → fade then `rs_load_screen_exit`).

So the level (data) owns the decision: it gets "level loaded" from the entity and must send `0x7c7c4365` back to close the
screen. On this offline run nothing sends it: the level logic waits on something else (the "Configuration..." panel suggests
an online setup step).

## Experiment `close_load_screen=1` (not tested)

Addresses added to `src/build/ps4-1.25/addr.h` (confidence `probable`):
- `ADDR_LOAD_SCREEN_MANAGER_PTR` `0x0d4b78e0` (`mov r15,[0x0d4b78e0] ; mov rdi,[r15+0x60]` at `0x08555941`/`0x08555984`,
  and `mov rax,[0x0d4b78e0] ; mov rdi,[rax+0x60]` at `0x08555e69`/`0x08555e75`).
- `ADDR_LOAD_SCREEN_IFACE_VTABLE` `0x0c8a7df0` (stored at object + 8 by `rs_load_screen_ctor`, `0x0858e062`).
- site `load_screen_exit_request` `0x0858f9c0` (interface slot `+0x08`, relocation of `0x0c8a7df8`), 32 bytes
  `48 8b 47 20 48 39 47 18 74 53 83 78 a8 02 75 4d 48 8d 47 f8 84 d2 89 b7 80 00 00 00 74 08 48 89`.

The client tick, 15 s after our level reaches state 13, checks the interface vtable, its slot `+0x08` and the 32 bytes, then
calls `iface->vtable[+0x08](iface, 0xaa041e8a, 0)` once, as the entity code at `0x08555e7e..0x08555e8c` does.

## Run 438 (artifact CI 438, commit b5e0aaf, close_load_screen=1) — console log and photo

Read in the log: state 13 at +53648 ms; +60076 ms load screen as before (state 1, 1 info shown, reason ExitFromScreen,
player present, phase 6); **+68672 ms `close_load_screen: calling exit(ExitFromEntity, 0)` → returned**; +70312 ms load
screen: **infos 0**, reason `+0x88 = 0xaa041e8a` (ExitFromEntity), state `+0x18` still 1. Nothing else logged afterwards.

Photo (user, a few minutes later): unchanged skate. logo screen with the "Configuration..." panel.

Deduced: the RimeLoadScreen object really closed (its info entry was removed, as in a normal exit), but the visible logo +
"Configuration..." screen stayed. That screen is therefore not this load screen: probably the front-end UI (menu flow) that
waits for an online setup step. `close_load_screen` alone does not unblock the game.

## `close_load_screen` removed (2026-10-10)

User decision: no menu or screen bypass; port the ReSkate PC local-profile functions instead so the game finishes its own
flow. The `close_load_screen` code and its addr.h entries were removed (the static findings above stay valid). The state 13
probe now also logs the local-profile readiness (entitlements `+0x238`/`+0x220`, play events `+0xc0`/`+0xb8`, loadout count),
which were 0 at state 9 in runs 434 and 437.

## Run 439 (artifact CI 439, commit a442f15, no bypass) — console log

Read in the log: state 13 at +54231 ms; +60069 ms: player present, phase 6; **profile: entitlements present 1 ready
(`+0x220`) 0, play-events present 1 ready (`+0xb8`) 0, loadout count 0**; load screen state 1 as before. No change logged
afterwards. User report: "Configuration..." now appears much sooner than in earlier runs (no timing in the log).

Deduced: during "Configuration..." none of the local-profile data ReSkate PC provides (entitlements ready, play events
ready, loadouts) is there.

## Run 442b (artifact CI 442, `lm_level=bam`, all local-profile keys on) — console log

Read in the log: request Root + `BAM_LevelRoot` at +21015 ms; state 9 at +37390 ms, **state 13 at +48001 ms** (no state 9
stall: `enable_chunks` also fixes BAM, which blocked there before run 435); +60058 ms player present, phase 6, entitlements
ready 1, play events ready 1, loadout count 0; +64953 ms `InitRecipeTemplates` (17 s after state 13, on Isle_Of_Grom it ran
before state 13), templates OK, +64985 ms loadout count 3; load screen unchanged (state 1, reason `0x888264fd`).
User report (waited 6 min): still "Chargement...", not "Configuration...".

Deduced: the level choice (Isle_Of_Grom vs BAM, ReSkate's own startup destination) does not change the panel. With the
three local-profile items in place the front-end still waits on something not identified yet.

## Run 443 (artifact CI 443, commit 5a5d9de, `expr_trace=1`, `lm_level=bam`) — console log

Read in the log: BAM state 13 at +53434 ms, `expr_trace: armed`; 487 distinct expression graphs seen until +215 s; 55 of
them run in every 5 s period until the end, all from pc 0 (≈150 runs per 5 s = once per frame, some 600 or 1200).
No graph resumes at a non-zero pc. Among the graphs whose bytecode references a native named in Ghidra:
- `e7ca650a` (layout 64 152 18 80, natives `0x02759c00`, `0x0655cf60`, `0x0367d1d0`), from +60221 ms in all 32 periods
  (4754 runs): `0x0367d1d0` = `rs_flow_post_spawn_progression_adapter`;
- `afde90d2` (3370 runs, 23 periods from +106 s): `rs_online_enabled_flow_adapter_b`, `rs_flow_has_entitlement_adapter`;
- one-shot graphs around +75..79 s: `640d7d67`, `152d62d8` (has_entitlement), `4ad6a879`, `820bfbb8`, `375c4ce9`,
  `eca12614`, `962dbb4c` (online_enabled_b), `897872d6` (character_readiness_out).
User report (waited 3 min): still "Chargement...".

Deduced: the post-spawn progression graph is evaluated every frame. Its native builds `"<id>:<state>"` and sends it with
`rs_play_event_send` (`rs_post_spawn_progression_apply` `0x02f2a900`, decompiled); on PC ReSkate's `send_event_hook`
records it locally, caches it and applies `:start` / `:complete` to the onboarding manager. Offline on PS4 nothing comes
back: the onboarding probably never advances. The natives list follows the fall-through chain only, so whether the send
really runs each frame is not proven: `log_event_send` logs it next.

## 1.29: `rs_load_screen_exit` — module `0x7a29210` (IDA `0x7e29210`) — confidence `probable` (2026-10-19)

Candidate hook "the player is fully in game" (one-shot UI init, e.g. ImGui). Static only, not tested on the console.

- From `ADDR_LOAD_SCREEN_VTABLE` `0xbcd6718` (IDA `0xc0d6718`; vtable entries are unrelocated module offsets, add
  `0x400000` in IDA): primary slot `+0x28` → `0x7a28200` = exit(reason, immediate), same body as 1.25 `0x0858f950`
  (`[rdi+0x28] != [rdi+0x20]`, `[rax-0x58] == 2`, `mov [rdi+0x88], esi`, `jnz` → exit, else fade `+0x96 = 1`).
  Secondary (object + 8) slot `+0x08` → `0x7a28270`, same with `this - 8`.
- Both tail-jump to IDA `0x7e29210`. Decompiled: releases `+0x70`, `+0x78`, `+0x10`, sets the last info entry state to 3
  (`*(v2 - 88) = 3`), posts a message (vtable IDA `0xc0e5e70`) with the reason `+0x88` on the context bus (`dword_C91B3E8`,
  `+0x38` active test). Same as 1.25 `rs_load_screen_exit`.
- Callers (all in the load screen class): `rs_load_screen_update` IDA `0x7e26c40` at `0x7e27047` (state 6 = shutdown) and
  `0x7e274d1` (fade reached 0, last entry shown = normal close after a load); exit slots `0x7e28218/60/91/db`;
  `0x7e286f0` (`sub_7E284A0`); `0x7e28f15` (message handler path, includes "client leaves level").
- 32 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 68 4c 8b 25 08 c8 41 04 48 89 fb 49 8b 04 24 48`.
  The first 17 bytes (`push rbp` … `sub rsp,0x68`) have no RIP-relative operand; byte 17 starts `mov r12,[rip+..]`.
- Signature: `void exit(LoadScreen *this)` (`rdi`). Game/UI thread (called from the load screen update and its message handler).
- Called once per load-screen close: boot load, each travel, and also when leaving a level or shutting down. To keep only
  "level loaded", test the reason `[this+0x88]` on entry (`0x61616576` LevelLoaded, `0xaa041e8a` ExitFromEntity — what the
  level entity sends on a normal load in 1.25 —, `0x888264fd` ExitFromScreen) or simply init once.
