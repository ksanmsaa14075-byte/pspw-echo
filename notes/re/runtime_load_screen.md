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
