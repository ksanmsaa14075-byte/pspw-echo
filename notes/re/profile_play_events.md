# profile play-event history (load / ready / send / complete_load / cache)

- Reference (`addr::profile::`): `load_contract` `0x855140`, `ready_contract` `0x856af0`, `send_contract` `0x858250`,
  `complete_load_contract` `0x84ec40`, `cache_contract` `0x857310`, `play_event_manager_vtable` `0x60df898`.
- ReSkate: `Extension/Profile/local_profile_runtime.cpp`.
  - `load_events_hook`: hydrate the manager from the JSON profile instead of the RPC.
  - `ready_hook`: `manager+0xb8 == 1` or hydrate.
  - `send_event_hook`: record the event locally.
- Method: PC call graph (`Skate.exe` reference build, objdump) vs PS4 eboot. Anchors: `backend_services`
  `0x0d1a41e8`, `rs_backend_get_progression_service` `0x02c28750` (both established in earlier notes).

## The manager

Play-event system of the level context. PS4: `sys = [onboarding+0x18] + [0x0d184828]`, present if `byte [sys+0xc0]`
(PC system offset global `0x147243658`, same `+0xc0`). Fields seen on both platforms:

| Offset | PC | PS4 | Meaning |
|---|---|---|---|
| `+0x28/+0x30` | read by `load` | read by `load` (`vmovups [rdi+0x28]`, refcount `[rdi+0x30]`) | owner handle copied into the request |
| `+0x38/+0x40` | — | vector, 0x40-byte records (iterated after the ready test) | pending events (to confirm) |
| `+0x58` | map (via `cache`) | map, djb2 key (`0x1505`, `*33 ^ c`) | loaded events by ID |
| `+0xb8` | `loaded` byte, set by `complete_load`, read by `ready` | same | **ready flag** |

### Constructor and vtable — confidence `sûr`

`rs_play_event_manager_ctor` `0x02f91cc0` (bytes `55 48 89 e5 53 50 48 8b 47 08 8b 0d 58 2b 1f 0a`, unique at 16) = PC `0x140857430`.
Both build the manager **in place** in the context system slot and write the same fields:

| Field | PC `0x140857430` | PS4 `0x02f91cc0` |
|---|---|---|
| `+0x00` vtable | `0x1460df898` (`addr::profile::play_event_manager_vtable`) | **`0x0c5fc5c8`** |
| `+0x20` secondary vtable | `0x1460df8b0` | `0x0c5fc600` |
| `+0x58` / `+0x80` hash sentinel | `0x147139f98` | `0x0cdf4860` |
| `+0x68/+0x6c`, `+0x90/+0x94` | `1.0f`, `2.0f` | `1.0f`, `2.0f` (`vmovsd` from `0x0ae5fe40`) |
| `+0x60`, `+0x88` | 1 | 1 |
| `word +0xb8` | 0 | 0 |
| `+0xc0` present | 1 | 1 |
| then, if setting `[+0x28]` | `0x140856be0`, `0x140857060` | `0x02f900c0`, `jmp 0x02f903e0` |

The PS4 also links the object into an intrusive list and checks the context hash `0xbf0f9789` (`[ctx+[0x0d10e100]]`).
PS4 vtable layout (Itanium, read through the R_X86_64_RELATIVE relocations): 5 primary slots
`0x037d62c0, 0x02f8fcd0, 0x02f900a0, 0x01187480, 0x02f90b10`, then `offset-to-top = -0x20`, typeinfo `0`
(no RTTI), then the secondary vtable at `0x0c5fc600`. PC (MSVC) has 11 slots: no 1:1 slot mapping.
ReSkate `valid_manager` (`[mgr] == vtable`) → compare with **`0x0c5fc5c8`** on PS4.

`+0xb8` is reset to 0 by the constructor (each new level context), and set to 1 only by `rs_play_event_on_load`.

## Caller: rs_flow_play_events_load — `0x02f2ad00` — confidence `sûr`

Only caller of `rs_play_event_load` (`0x02f2adb5`). It is a Flow native: GUID `df3d047a 93a6e548 8de69eda a8212878`
= PC native `0x140824350`, the only caller of PC `load` (`0x14082450d`). It also reads `ready` inline (`0x02f2ad68`),
like PC (calls `ready` at `0x14082438f`/`0x1408243f3`). Bytes `55 48 89 e5 41 57 41 56 53 50 66 66 66 64 48 8b`, unique at 32.

## rs_play_event_load — `0x02f91350` — confidence `sûr`

- First 16 bytes `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` (generic), unique from 32 B.
- PC `0x140855140`: `if (!backend_services) return; ... [mgr+0x28], [mgr+0x30]; svc = 0x140690590(backend); request(svc, callback 0x14084ffe0)`.
- PS4: `r14=[0x0d1a41e8]; if(!r14) skip` (`0x02f91373`); copies `[rdi+0x28]` (16 B, refcount `[rdi+0x30]`);
  functor `0x02fa2940` (manager) / **`0x02fa2950`** (invoker); `svc = 0x02c28750(backend)` at `0x02f91426`;
  `if (svc) 0x03ca5540(svc, &req)` (the getPlayEvents RPC client, contains `"Failed to get progression service"`).
  Both platforms test `svc` against null here (PC `0x1408551bf`), then call the RPC (PC `0x140326d40`).
- Same TU neighbor as `send` on both platforms (PC `0x855140`/`0x858250`, PS4 `0x02f91350`/`0x02f90cb0`).

## rs_play_event_on_load — `0x02fa2950` — confidence `sûr` (= `complete_load` + `cache` inlined)

- First 16 bytes `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec`, unique from 24 B.
- PC `0x14084ec40(ctx, err, events)`: `if (err.code == 0) { mgr[0xb8] = 1; for (ev) cache(mgr, ev+0x10); ... }`.
- PS4: `cmp dword [rdi+0x20],0` (error code) → `0x02fa2a1d`: `mov byte [rax+0xb8],1` (`c6 80 b8 00 00 00 01` at
  `0x02fa2a27`), then loops over events: copy ID string, djb2 hash, `rs_play_event_map_insert` `0x02fa2fc0` into
  `mgr+0x58`, plus `0x02f916f0([mgr+0x18], ...)`.
- `cache_contract` (PC `0x857310`) has no PS4 function: **inlined** here.

## ready — inlined at 7 places — confidence `sûr`

PC `0x140856af0`: `s = setting(0x147243cb0) cached in 0x1471f86f8; if (s && s[0x28]) return mgr[0xb8]; return 1;`.
PS4: setting cache global **`0x0d136db0`**, same `byte [s+0x28]` gate, then `cmp byte [mgr+0xb8],0`. Sites:

| PS4 read | Container |
|---|---|
| `0x02f292ee` | `FUN_02f28990` |
| `0x02f2ac62` | `FUN_02f2abf0` (bool; full chain: TLS ctx → onboarding `[+0x90]` → `[+0x18]` → play-event sys `[+0xc0]` → setting → `+0xb8`) |
| `0x02f2ad68` | `FUN_02f2ad00` |
| `0x02f2ae9b` | `FUN_02f2ae50` |
| `0x030cff35` | `FUN_030cfea0` |
| `0x0367d2cb` | `FUN_0367d250` (Flow adapter area) |
| `0x0367d3db` | `FUN_0367d360` (Flow adapter area) |

PC `ready` has 4 direct callers. PS4 has no function: inlining (not version).

## send — `rs_play_event_send` `0x02f90cb0`

See `progression_service_guard.md` (`probable`). Called from the post-spawn path `0x02f2ab60` and from `0x030d03f1`.

## Writers of `+0xb8` and porting approach

Only writer found: `rs_play_event_on_load` (sets 1 on success). The manager region was reviewed, but there was no
global scan, so constructor zeroing is not located on PS4. Same situation as `entitlements_ready` (`mgr+0x220`).

Proposal for the plugin (later, not now):
- Hook `rs_play_event_load` (`0x02f91350`, real function, two callers to list). Offline: hydrate `mgr+0x58` from
  `/data/ReSkate/` using the game's own insert path (`0x02fa2fc0`), then set `mgr+0xb8 = 1`. Do not send the RPC.
  This replaces `load_events_hook` and makes the 7 inlined `ready` reads true, with no per-site patch.
- `send`: hook `rs_play_event_send` (`0x02f90cb0`) to record locally (ReSkate `send_event_hook`).
- Done: caller (`0x02f2ad00`), record layout (below), vtable (`0x0c5fc5c8`).

## Native event record — identical to PC — confidence `sûr`

ReSkate `NativeEvent` (`Extension/Profile/runtime_internal.h`, static_assert size 0x40) vs PS4 reads in
`rs_play_event_on_load` (list node = `[next][prev]` then the event at node `+0x10`):

| Event offset | ReSkate field | PS4 read (node offset) |
|---|---|---|
| `+0x00` | `id` (`NativeStringView`, 0x18) | `[r15+0x10]` ptr, `[r15+0x18]` size, flag byte `[r15+0x1f]` |
| `+0x18` | `context` (0x18) | `[r15+0x28]`, `[r15+0x30]`, flag `[r15+0x37]` |
| `+0x30` | `timestamp` u64 | `[r15+0x40]` |
| `+0x38` | `count` i32 (+4 padding) | `[r15+0x48]` |

String layout (`Engine/Game/Abi/native_string.h`): 16 bytes storage, then an allocator pointer.
SSO if size < 16: chars in place and `storage[15] = 15 - size`. Otherwise `{ptr, u32 size, u32 cap|0x80000000}`.
The PS4 code tests the sign of byte 15 and reads `ptr/size` exactly this way. The same encoding is seen in every
PS4 string build (`strlen` → `< 0x10` → `(len) ^ 0x0f`, else `| 0x80000000`).

## Hydration recipe (ReSkate PC) and PS4 equivalents

ReSkate `hydrate(manager)`: for each saved event, `cache(manager, &NativeEvent)`. Then `success(error)` and
`complete_load(&manager, error, empty_list)`, which sets `+0xb8 = 1` and refreshes the graph.
On PS4 `cache` and `success` are inlined, so there is no function to call. Two options, to choose when writing the plugin:
- call `rs_play_event_on_load` `0x02fa2950` directly with a success error (code 0, empty-string sentinel `0x0d0aee48`)
  and a **non-empty** list built with the native layout above. It runs the game's own insertion for each event and sets `+0xb8`.
  Argument order differs from PC: PS4 `(rdi=&err, rsi=&list, rdx=&mgr)` vs PC `complete_load(&mgr, err, list)`.
- or insert via `rs_play_event_map_insert` `0x02fa2fc0` (signature to decode) and then call `0x02fa2950` with an empty list.
The first option is the closest to ReSkate. Its list node allocation must use the game allocator: `à vérifier`.

Version notes 0.32.2 → 1.25: no difference found. `ready` and `cache` are inlined (compiler). Offsets `+0x28/+0x30/+0xb8` are unchanged.

## Port: `local_play_events=1` (2026-10-10, not tested)

ReSkate `load_events_hook` hydrates the manager from the JSON profile, then it is ready. For a profile with no saved events
this equals `rs_play_event_on_load` with an empty, successful response: `mgr+0xb8 = 1`, nothing inserted. The client tick
(game thread) writes `+0xb8 = 1` whenever the manager is present (`+0xc0 == 1`) and `+0xb8 == 0` (the constructor resets it
per level context). Manager = `[client+8] + [0x0d184828]` (state 9 / 13 probes: present 1, ready 0 in runs 434, 437, 439).
Not done yet: hydrating saved events (`rs_play_event_map_insert` `0x02fa2fc0`) and recording sent events (`send`).
The `local_entitlements` write uses the same helper and now also runs every time the byte is 0 (per level context).

## Run 441 (artifact CI 441, commit 6e2e1d7, `local_play_events=1`) — console log

Read in the log: +4722 ms `entitlements: manager 0x102e458370, +0x220 set to 1`; +20619 ms (splash, client state 8,
just before state 9) `play_events: manager 0x102e451aa0, +0xb8 set to 1 (was 0)`; Root + Isle_Of_Grom state 13 at
+59311 ms; +60044 ms `profile: entitlements present 1 ready 1, play-events present 1 ready 1, loadout count 0`; load
screen unchanged (`reason 0x888264fd`, spawn phase 6). Last line at +60044 ms: no probe change afterwards. User report
(waited 4 min): the panel stays on "Chargement...".

Deduced: play-event readiness alone does not release the panel. No second write logged, so the manager built on the splash
is the one still present in state 13. Remaining visible gap: loadout count 0 (#7, `profile_onboarding_starter.md`).

## Update 1.29 — `rs_play_event_on_load` (2026-10-13) — confidence `sûr` for the address, call `à vérifier`

IDA `eboot_129.i64` (IDA ea = module offset + `0x400000`):

| Name (renamed in IDA) | IDA ea | Offset (`addr.h`) | Evidence |
|---|---|---|---|
| `rs_play_event_on_load` | `0x25a7910` | `0x21a7910` | Only function with `mov byte [rax+0xb8],1` (`0x25a79e7`) after `cmp dword [rdi+0x20],0`; djb2 loop (`5381`, `*33 ^ c`) then `rs_play_event_map_insert(&out, mgr+0x58, &id, hash)`; copies node `+0x40` (timestamp) and `+0x48` (count). Same body as 1.25 `0x02fa2950`. |
| `rs_play_event_load` | `0x2590300` | `0x2190300` | Only caller of `on_load` (functor invoker stored at `0x259033a`), reads `backend_services` `0xcaa09c8` (= `ADDR_ENGINE_BACKEND_SERVICES` `0xc6a09c8`), functor `this = manager`. |
| `rs_play_event_map_insert` | `0x25a7fb0` | — | find-or-insert into `mgr+0x58`. |

First 32 bytes of `on_load` (unique from 24 B): `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 58 4c 8b 3d 08 e1 c9 09 48 8d 0d 19 4a 31 0a c5`.

Call contract read in the decompiled body (`rdi = &error, rsi = &list, rdx = &manager`):
- `error`: `[+0]` message `char*`, replaced by the sentinel `0xc8bc348` and freed afterwards unless it is null or the sentinel; `dword [+0x20]` code, 0 = success.
- `list`: `{sentinel*, control block*}`, both zeroed by the handler. The control block (refcounts at `+8`/`+0xc`) is the only thing it releases: with a null block it frees nothing. The sentinel's `[0]` is the first node; nodes are circular back to the sentinel.
- node: `[next][prev]` then the ReSkate `NativeEvent` at `+0x10` (table above, unchanged). Strings are only read: the id is copied into a game allocation for the hash, the map entry strings are assigned by copy, and `0x25906d0([mgr+0x18], node+0x10)` copies the id again before posting its graph event.
- after the loop: graph event post on `[mgr+0x18]`, then each 0x40-byte pending record `[mgr+0x38, mgr+0x40)` goes through `0x26f3d60`.

Port (`local_play_events=1`, not tested): the client tick calls `on_load` with the events saved in `profile.sqlite3`
(empty list if none), instead of writing `+0xb8`, and again with the full list after each send (table revision change).

### Run (CI build of ba7d02c, 2026-10-13) — console log — `validé console`

Read in the log: `site play_event_on_load at 0x25a7910: bytes OK (32)`; `save db: 2 play event(s) loaded`; +10054 ms
`play_events: manager 0x102e4226d0, 2 saved event(s) loaded (revision 0), +0xb8 1 (was 0)`; +31084 ms same manager,
`+0xb8` back to 0, loaded again; +70.7 s sends of `unlock_quickdrop:singular` and `CompleteFTUE:singular`, then
`(revision 2)` reload and `save db: 2 play event(s) saved ... count 2`. No crash. Database: both events at count 2.

Deduced: the game sends both events again at each boot even though they are loaded with count 1 (sender not checked).
