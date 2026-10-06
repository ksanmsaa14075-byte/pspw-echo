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

PS4 vtable (`play_event_manager_vtable`): not located yet. Needed for ReSkate's `valid_manager` check.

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
- Before hooking: list callers of `0x02f91350`, decode the event record layout in `0x02fa2950`, and find the PS4 vtable.

Version notes 0.32.2 → 1.25: no difference found. `ready` and `cache` are inlined (compiler). Offsets `+0x28/+0x30/+0xb8` are unchanged.
