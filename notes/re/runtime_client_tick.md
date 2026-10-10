# runtime: client tick (client update), client fields, loading screen, can_load

Reference: `addr::runtime::client_tick` PC `0x2e77190`, prefix `40 53 57 41 55 41 56 48 83 ec 38 8b 81 c4 00 00 00`,
`void tick(client, update)` (`Runtime/runtime_internal.h`). ReSkate hooks it and runs its work **after** the original
(`Runtime/client_tick.cpp`, `tick()`), on the engine thread.

Found on 2026-10-10, read-only (Ghidra MCP + `input/eboot.bin`). Ghidra addresses (image base `0x1000000`).

## PC client_tick and its caller

PC `0x142e77190` starts with `eax = [client+0xc4]; if (eax == 0xe || eax == 0x18) skip; rcx = [client+0x190]; ...`.
Its only caller (byte scan of `.xtls` for `call rel32`) is `0x142e76515`, inside the client update:
```
call 0x1418cf580 / 0x1418d5310          ; post on the context message bus ([client+8] + bus offset)
cmp qword [r14+0x80], 0 ; setne al ; mov [r14+0x88], al
mov rdx, rdi ; mov rcx, r14 ; call client_tick     ; (client, update)
loop: [comp]->vtable[+0x160](comp, update)   ; then client->vtable[+0x168](client, update)
```

## PS4: client_tick is inlined in rs_client_update — `0x0675f840` — confidence `sûr`

Byte search of `mov eax, [reg+0xc4]` followed within 24 bytes by `cmp eax, 0xe` and `cmp eax, 0x18`: one hit, `0x0675fadb`.
Raw disassembly around it (`objdump` on `input/eboot.bin`):
```
675faa6: mov rax,[r14+0x8] ; mov ecx,[rip+..] (0x0d10cc58 = bus offset) ; cmp byte [rax+rcx+0x38],0 ; ...
675fac6: call 0x26af2d0                      ; post on the bus (PC 0x1418d5310)
675facb: cmp qword [r14+0x80],0 ; setne byte [r14+0x88]
675fadb: mov eax,[r14+0xc4] ; cmp eax,0xe ; je .. ; cmp eax,0x18 ; je .. ; mov rdi,[r14+0x190] ; ... mov r13,[r14+0xc8]
```
Same sequence as PC, with the tick body inlined (no call). The enclosing function starts at `0x0675f840`
(`push rbp` after `nop` padding; `rdi` → `r14` = client, `rsi` → `rbx` = update). Ghidra's `get_function_by_address` does not
cover `0x0675fadb` (function body split), but the xref list shows `FUN_0675f840` reading the level-request records
`0x0af6f5b0`/`0x0af6f5c0` (it handles the client's level messages).

- Only caller: `FUN_068eb220` (`0x068eb269`), a delegate thunk: client = `[[ctx]+[0x0d10d498]]`, copies a 0x24-byte update struct
  to the stack and calls `rs_client_update(client, &update)`.
- Hook point for the PS4 port: **entry of `rs_client_update`**, work done after the original returns, i.e. after the inlined tick
  **and** after the rest of the update (component `+0x160` loop, client `+0x168`). PC runs its work right after the tick, before
  those calls: one-frame difference at most.
- 32 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec a8 04 00 00 48 8b 05 a5 b7 2b 06 c5 fb 10 0d 15`.
  The first 20 bytes (`push rbp` … `sub rsp,0x4a8`) have no RIP-relative operand; byte 20 starts `mov rax,[rip+..]`. A Detour
  displacing exactly 20 bytes is safe.

## Client fields used by ReSkate, checked on PS4

| Field | PC use | PS4 evidence | Confidence |
|---|---|---|---|
| `+0x08` context | `native_context`, bus | `rs_local_level_request` and `rs_client_update` read `[client+8]` then `+ [0x0d10cc58]` | `sûr` |
| `+0xc4` state (13/21 = local world) | `update_model` | inlined tick compares `0xe` / `0x18` like PC; values 13/21 **not** checked | `probable` |
| `+0xc0` game type (0 single player, 1 hosted) | `update_model` | not read in the code seen | `à vérifier` |
| `+0x198` current LevelDescription | `read_world_description(client+0x198)` | `0x06768e2e`: `rs_level_description_copy(client+0x198, msg+0x18)` (client copies the level message's description) | `sûr` |
| vtable +0x78 = `rs_local_level_request` | `client_vtable + 0x70` | `runtime_level_request.md` | `sûr` |

The plugin logs these values (read-only) to confirm them on the console before relying on them.

## Level registry entry `+0x68` = description flag `+0x2c` — confidence `sûr`

ReSkate passes `level_flag68` (registry metadata `+0x68`) as the description byte `+0x2c`. PS4 native code does the same:
`FUN_069218e0` at `0x06921c53..0x06921c9e` walks `[[0x0d4d8b48]+0x20..+0x28]`, compares `[meta+0x48]` with the name
(table `0x0cdf3950`), then `movzx eax, byte [meta+0x68]` (0 if not found) and `mov byte [r13+0x2c], al`.

## loading_screen::prepare — not needed

`Extension/World/loading_screen.cpp`: only picks a custom loading-screen widget for custom maps, and only when its own hook on
`addr::level_loading::loading_screen_select_contract` is active (`if (!s.active) return;`). No effect on the request itself.
Skipped for phase 1.

## can_load — what is native

`RequestScheduler::can_load` is ReSkate bookkeeping (`tick_ready`, `healthy`, `loader_ready`, no request in flight).
The native part is `native_context()` (`Runtime/client_context.cpp`) and the splash test (`client_tick.cpp:990`):
- `*client == client_vtable`, `client_vtable + 0x70 == local_level_request` (PS4 `+0x78`);
- `[client+8]` = context; context type hash `0xbf0f9789` at `engine::context_type_offset` (not mapped on PS4);
- message bus active: `byte [context + bus + 0x38] == 1`, queue `[context + bus + 0x28]` valid. **Needed on PS4**:
  `rs_local_level_request` posts to `(active ? context + bus : 0) + 0x20`, i.e. to address `0x20` when the bus is inactive;
- game type 0 with no connection (or an owned local server), game type 1 hosted: connection / server / controller vtables not mapped;
- state 13 or 21, level registry readable and non-empty, current description `client+0x198` level ==
  `levels/Game/DingoLevel_Splash/DingoLevel_Splash`.

Test A uses: client vtable, state 13/21, game type 0, bus active, description == splash, both levels in the registry.
Not used (not mapped): context type hash, connection/server checks, `level_description_layout`.

## Console test A (artifact 417, commit `8ad3024`, 2026-10-10)

```
client 0x1043f289f0 vtable 0xb96f730 (Ghidra 0xc56f730), expected 0xb96f730: MATCH
[+30455 ms] client state 0, game type 1, level ''
[+36019 ms] client state 4 ... [+36041 ms] state 6, level 'levels/Game/DingoLevel_Splash/DingoLevel_Splash'
state 7 (+37983), 8 (+39867), 9 (+54139), 10 (+54441), 12 (+54895), 13 (+55961 ms), splash
```
- **`engine::client_vtable` = Ghidra `0x0c56f730`: `validé console`** (live client object, base + `0xb56f730`).
- `rs_client_update` hook: installed (20 bytes displaced), no crash, ran the whole session.
- `client+0x198` description: `validé console` (splash level name read through it).
- `client+0xc4` state reaches **13** on the splash, as on PC: `validé console` for the splash value.
- `client+0xc0` game type is **1 (hosted)** on the splash, not 0. Test A's gate required 0, so **no level request was made**
  and the session-failure screen appeared as usual. Gate relaxed to game type 0 or 1 for the next test.

## Console test A, second run (artifact 418, commit `f6ac2a4`, 2026-10-10): request accepted, load stalls

```
[+37185 ms] client state 13, game type 1, level 'levels/Game/DingoLevel_Splash/DingoLevel_Splash'
level registry: 0 DingoLevel_SDM_INT_001, 1 levels/game/BAM_LevelRoot/BAM_LevelRoot, 2 DingoLevel_Splash,
  3 DingoLevel_Isle_Of_Grom, 4 Levels/Game/DingoLevel_Root/DingoLevel_Root, 5 DingoLevel_FTUE_Island, 6 DingoLevel_SDM_INT_002
[+37876 ms] level_request: Levels/Game/DingoLevel_Root/DingoLevel_Root + levels/game/BAM_LevelRoot/BAM_LevelRoot, flag 1 ... returned
[+37942 ms] state 14 (Leaving level), level 'Levels/Game/DingoLevel_Root/DingoLevel_Root', lm 'levels/game/BAM_LevelRoot/BAM_LevelRoot'
[+38019 ms] state 5 (Starting server) -> +42392 7 (Waiting for level) -> +47404 8 (Starting level load) -> +59371 9 (Loading level)
```
State names: `reference/ReSkate/Engine/Game/World/client_state.h`.
- `rs_local_level_request`, `rs_string_assign`, `rs_level_description_destroy`, the inlined LevelDescription init and the flag
  (`metadata+0x68` = 1 for the root): **`validé console`** (the game took the request, no crash, the client description became Root + BAM).
- The session-failure screen did not appear; the screen shows "Chargement..." (user photo).
- **Stalled in state 9 "Loading level"** for > 4 minutes (user report; log unchanged after +59 s). The splash went 9 → 10 in 0.1 s.
- State queue: `FUN_06764150(client, state)` appends a requested state to the list at `client+0xe0` (count `+0x120`).
  Callers push 5, 13, 14, 19, 21, 22 (`rs_client_update`, `FUN_06767ea0`, `FUN_06767340`, `FUN_06768880`). What makes 9 → 10 not found yet.

## State machine: what state 9 "Loading level" waits for (read-only reverse, 2026-10-10)

In `rs_client_update` (raw disassembly `0x06760cfa..0x06760f34`):
1. `next = FUN_06763610(client, update, state)` (state step). If `next != state`, `next` is appended to the requested-state list
   (`client+0xe0`, count `+0x120`; same list as `FUN_06764150(client, state)`).
2. A pending state is applied only if every listener in `[client+0x3e8, +0x3f0)` accepts it: `listener->vtable[0](listener, client,
   current, next)` must return non-zero, else the transition waits (`je 0x676220e`). Then `mov [r14+0xc4], r13d` (`0x06760f34`, the
   only store to `+0xc4` in the client code) and the transition is logged by name (table `0x0c7c2f40`).

`FUN_06763610`: for most states, calls a client vtable slot chosen by state: slot index `qword [0x0af6fc48 + state*8]`, argument
`dword [0x0af6fd10 + state*4]`, valid when bit `state` of `0x1cbe76f` is set. Resolved with the eboot relocations
(live client = base vtable `0x0c56f730`):

| state | slot | handler |
|---|---|---|
| 5 Starting server | +0xc8 | `0x06765220` |
| 6 Waiting for server | +0xd0 | `0x06765760` |
| 8 Starting level load | +0xf0 | `0x02ab8410` |
| **9 Loading level** | **+0xf8** | **`0x06766160`** |
| 10 Waiting for link | +0xc0 | `0x06765200` |
| 13 Level active | +0x100 | `0x02ab8330` |

State 9 handler `FUN_06766160` (decompile):
```c
conn = *(context + u32[0x0d2fe418]);                 // context = [client+8]
next = conn ? 10 - conn->vtable[+0x48](conn) : 10;    // busy() == 1 -> stay in 9
if (byte client[0x408] && byte client[0x440]) return 14;   // leave level
if (byte client[0x1c4] == 0) next = 11;
return next;
```
- `0x0d2fe418` = PS4 `engine::context_client_connection_offset` (PC `0x14715d5e8`): PC `0x142e98ef0` (`placement_connection_contract`)
  is `return *(*ctx + [0x14715d5e8])`, and PC client_tick calls `[conn->vtable + 0x40]` on it (PS4 `+0x48`, two destructors).
- **So state 9 stays as long as `client_connection->vtable[+0x48]()` returns 1.** Game type 1 (hosted): the connection is to the
  local server started in state 5. Which connection class (vtable) and what `+0x48` tests are **not known statically**: the field is
  only read (60+ readers, no writer found by xref). The next console log gives the vtable and the `+0x48` target.
- Online service or data load: **not decided yet**. Nothing in the state 9 handler itself touches an online service. It depends on
  what the connection's `+0x48` waits for (e.g. the local server finishing its level load, which itself may wait on something).

Test probe (watcher thread, every 5 s while state == 9, read-only, logs changes only): connection pointer, its vtable and `+0x48`
target (Ghidra), client `+0x408`, `+0x440`, `+0x1c4`, pending-state count, entitlement manager present/ready (`ctx+[0x0d168dd0]`,
`+0x238`/`+0x220`), play-event manager present/ready (`ctx+[0x0d184828]`, `+0xc0`/`+0xb8`), loadout manager array count
(`[[0x0d1afa40]+8]`, count at `-4`). `async_prepare_character` keeps no readable state (promise completed in place): not probed.

## Console probe of state 9 (artifact 420, commit `430e731`, 2026-10-10)

Same run as before up to the request (+39 s), then 14 → 5 → 7 → 8 → **9 at +67.8 s**, still loading at the user's check. Probe at +70 s:
```
connection = 0x1043db8c70, vtable (Ghidra) = 0x0c7b3fc8, busy fn [+0x48] (Ghidra) = 0x067923b0
client +0x408 = 0, +0x440 = 0, +0x1c4 = 1, pending states = 1
entitlements present = 1, ready (+0x220) = 0
play-events present = 1, ready (+0xb8) = 0
loadout array count = 0
```
(no change logged afterwards: all values constant.)

- Connection `+0x48` (`0x067923b0`, raw disassembly): `cmp dword [rdi+0x120], 0 ; sete al ; ret`.
  **State 9 stays while `connection+0x120 == 0`.** `+0x408`/`+0x440` = 0 and `+0x1c4` = 1 rule out the 14 and 11 exits.
- `connection+0x120` is a status word, written only in the connection code (`0x06787000..0x06790000`):
  `2` (with a 32-bit id at `+0x124`) in `0x067876e0` (vtable slot `+0x38`, a connect function: `mov qword [r14+0x120], 0x102cbecd00000002`
  at `0x06787aa2`); `3` at `0x0678883f`; `4` in several slots (`0x067882a0` …); `0` in slot `+0x30` (`0x06787660`: status 4 →
  `call 0x067874f0`, status ← 0; status 3 → 4 when `[+0x50]` is null or `byte [[+0x50]+0x45a0] == 0`).
  Interpretation (`probable`): 0 = not connected, 2 = connecting, 3/4 = closing. **The client is not connected to the hosted local
  server of the new level.** On the splash the same step took 0.1 s.
- Entitlements / play-events / loadout are not ready (0), as expected offline, but **the state 9 handler does not read them**.
  They do not gate 9 → 10 directly. They may still gate the local server side (not checked).
- Conclusion so far: the stall is **not a data load (files/bundles/PlayGo) in the client state machine** and not one of the
  profile flags; it is the client connection to the local hosted server never starting (status stays 0). Whether the server side
  is stuck on an online service is the next question.

Next (read-only): the local server object (PC `engine::game_server` / `server_vtable`, its state) and who calls the connection's
connect slot `+0x38` (`0x067876e0`).

## States 5, 6, 7, 8: server start and client connect (read-only reverse, 2026-10-10)

Handlers (client vtable slots, see table above). `launcher = [client+0xd0]` (server launcher object, vtable logged by the next probe).

- **State 5 "Starting server"** `0x06765220`: stays 5 while `launcher->vtable[+0x58]()` is true. Otherwise builds the server start
  parameters from the client: description `client+0x198` (copied), game type `+0xc0`, bytes `+0x4aa`/`+0x4ab` (passed through the
  listeners at `[0x0d4d92c8, 0x0d4d92d0)` slot `+0x1a0`, which may change them), `+0x4a8`/`+0x4a9`, and
  `FUN_06921720(client+0x1a8 = asset)`; calls `launcher->vtable[0](launcher, &params)`, returns **6**.
- **State 6 "Waiting for server"** `0x06765760`: stays 6 until `launcher->vtable[+0x70](&server, &port)` is true. Then builds
  `"%s:%u"` with host `"127.0.0.1"` if `byte +0x4aa`, else `"localhost"` if `byte +0x4ab == 0`, else `""`, and calls
  `FUN_06788210(connection, "host:port", client+0x450)` → returns **7**.
  `FUN_06788210`: `if (FUN_0a8f64d0(addr, &sockaddr)) { FUN_06787b90(conn, ...); FUN_06787740(conn, &sockaddr); }`.
  `FUN_0a8f64d0` splits at `':'` and resolves the host with `FUN_0a8f14d0`. **If parsing/resolution fails, no connect is started and
  the connection status stays 0** — exactly what state 9 waits on. Host `""` (`+0x4aa == 0 && +0x4ab != 0`) is a candidate failure.
- **State 7 "Waiting for level"** `0x06764e80` (slot `+0xb8`, also entered from `FUN_06763610`'s special case): waits for the pending
  level list (`+0x298`, count `+0x298`/`[0x53]`) and the registry/listener checks, then copies the description → **8**.
- **State 8 "Starting level load"** `0x02ab8410`: `launcher->vtable[+0x28]()`, `FUN_06765b60(client)`, clears `+0x40a`/`+0x440` → **9**.

**"Skipped" state 6**: not a skip. `rs_client_update` applies every pending state in one update (loop `0x06760e68..0x06760f2e`), and
the plugin logs once per update. On the splash, 5 was the unseen one (4 → 6); on our load, 6 (5 → 7). Reaching 7 means the state 6
handler returned 7, i.e. **it did call `FUN_06788210`**; whether its address parse/resolve succeeded is unknown.

Bytes `+0x4aa`/`+0x4ab`: a client message handler sets `word [client+0x4aa] = 1`, `dword [client+0xc0] = 0`, `byte [+0x409] = 1`
(`0x06768e33`, in `FUN_06768880`, vtable `+0x88`). The hosted request message carries `+0x48 = 0`, `+0x49 = FUN_069215e0(asset)`,
`+0x4a = 1`; how they reach `client+0x4a8..+0x4ab` is not traced yet. The next probe logs `client+0x4a8..+0x4ab`, the connection
status/id and the launcher vtable, and the `rs_local_level_request` hook logs the game's own request for comparison.

Host resolution `FUN_0a8f14d0(host, port, &sockaddr)`: `""` → `sceNetCtlGetInfo(14 = IP address)` (failure ignored, address 0);
`"localhost"` → `sceNetCtlGetInfo(14)` + `sceNetInetPton`, **fails if the console has no IP**; `"127.0.0.1"` → `FUN_04da3ee0`
(pton); anything else → resolver `FUN_04ddefd0(host, 1000)` (DNS, would fail offline). The test console has a LAN IP (FTP works),
so all three host forms used by state 6 should parse. A connect that starts and then fails (status 2 → 3/4 → 0) remains possible.

## Console run with the request hook (artifact 421, commit `44112c5`, 2026-10-10) — correction

```
[+31381 ms] rs_local_level_request(client 0x1043f289f0 vtable Ghidra 0xc56f730, desc 0x7eeb65db0, p3 0x0, p4 0x0) from Ghidra 0x800b8419b
  desc: e0 0c 41 0a 00 00 00 00 48 ee 4a 0c ... 01 00 00 00     (+0x2c flag = 1)
  start '' / asset 'Levels/Game/DingoLevel_Root/DingoLevel_Root' / lm_start '' / lm_level 'levels/game/BAM_LevelRoot/BAM_LevelRoot'
  attributes = empty array (0x0b010ce0), count 0
state 9 at +68.4 s; probe +70 s:
  connection status (+0x120) = 3, id (+0x124) = 0x102cbecd, client +0x4a8..+0x4ab = 0x01000000 (+0x4ab = 1),
  launcher [client+0xd0] vtable Ghidra 0x0c400ca0, pending states = 1, the other values as before
```
- **The game's own splash load does not call `rs_local_level_request`**: the only call logged is ours (return address in the plugin).
  A field diff against a native request is therefore not possible this way. Next run logs the client's splash description
  (`client+0x198`, with its attribute array) instead, which is what the game itself built for the splash.
- **Correction of the previous section: the connection is not idle.** Status is **3** (with the id `0x102cbecd` written together with
  status 2 by the connect function), so `connection->vtable[+0x48]()` = `(status == 0)` = 0 and the state 9 handler returns **10**.
  The previous run did not log the status: "status 0" was an inference from the constant state, and it was wrong.
- **So 9 → 10 is requested (pending states = 1) but not applied.** In `rs_client_update` a pending state is applied only when
  `byte [client+0x188] == 0` (`0x06760cec`) and every listener in `[client+0x3e8, +0x3f0)` accepts it (`listener->vtable[0](listener,
  client, current, next)`, `0x06760e90`). One of these holds the transition.
- Host string: `+0x4aa = 0`, `+0x4ab = 1` → host `""` → address from `sceNetCtlGetInfo(14)`; the connect did happen (status 3).

Next probe: `client+0x188`, the first pending state value, the listener count and each listener's vtable and `vtable[0]`.

## Console run 422 (commit `2452712`, 2026-10-10): the two state listeners, splash description

Read in the log (game left > 1 h in state 9, probe at +70 s, no value changed until the watcher stopped at 10 min):
```
client +0x188 = 0, first pending state = 0xa (10), state listeners = 2
listener 0 vtable Ghidra 0x0c56f928, accept fn 0x06769640
listener 1 vtable Ghidra 0x0c400d70, accept fn 0x0108d690
connection status 3, id 0x102cbecd; entitlements/play-events ready 0; loadout count 0 (as before)
splash description (client+0x198): start '', asset 'levels/Game/DingoLevel_Splash/DingoLevel_Splash', lm_start '', lm_level '',
  attributes = empty array 0x0b010ce0 (count 0), +0x2c flag = 1
our request: same layout, asset Root, lm_level BAM, attributes count 0, flag 1
```
- `+0x188 = 0` and pending = 10: the transition 9 → 10 is held by a listener (read in the log + `0x06760cec` logic).
- Splash vs our description: **no attribute on either side**; same flag (1); only asset/lm_level differ. Nothing to add to the request.

Static reverse of the accept functions (`listener->vtable[0](listener, client, current, next)`):
- **Listener 0 `0x06769640`** (vtable `0x0c56f928` = a secondary vtable of the client itself, `client = listener - 0x40`):
  `next == 13` → `[0x0d4d9280]->vtable[+0xa8]()`; `current == 9`: `next == 24` → 1, `next == 14` → `FUN_06766270(client)`,
  **otherwise `client[+0x80] != 0`**; `current == 24` and `current == 13` other checks. For 9 → 10 it reads only `client+0x80`.
- **Listener 1 `0x0108d690`** (vtable `0x0c400d70`, next to the launcher vtable `0x0c400ca0`): `next == 8` → every item of the list
  `*(listener - 0x2f8)` must answer `vtable[+0x70]()`; **`current == 9` → every item must answer `vtable[+0x78]()`**.
- Neither function reads a known candidate directly (character_readiness `0x02ef11d0`, `mgr+0x220`, `mgr+0xb8`, the loadout array,
  async_prepare_character). They may depend on them indirectly.
- `client+0x80` (deduced): refcounted copy of `client+0x190`, made in the inlined tick at spawn phase 6 (`0x067607d0..0x067607f8`).
  The tick runs a spawn sub-state machine on `[[client+0xc8]+0x3978]` (0..7, jump table `0x0af6f820`), only when `client+0x190`
  is non-null (`0x0675faf4`). `client+0x190` is cleared on level exit (`0x067608af`, `0x067608e5`); its setter is not found yet.

Next probe: `client+0x80`, `client+0x190`, spawn phase, and listener 1's item list (vtables and `+0x78` targets).

## Console run 423 (commit `9e1f3f5`, 2026-10-10): listener 0 refuses, spawn machine stuck at phase 3

Read in the log (state 9 at +72.6 s, probe at +75 s, constant afterwards):
```
client +0x80 = 0 (listener 0 needs != 0), client +0x190 = 0x1200012e60, spawn phase [[client+0xc8]+0x3978] = 3
launcher list (listener 1) = 0xc5 items; items 0..2 vtables 0x0c8f5208 / 0x0c89d810 / 0x0c78f718, all [+0x78] = 0x010a8f90
pending state 10, +0x188 = 0, connection status 3 (as before)
```
- `0x010a8f90` = `mov al,1 ; ret` (read in the eboot): those listener 1 items always accept. 194 items not sampled.
- Deduced: **listener 0 refuses 9 → 10 because `client+0x80 == 0`**; `client+0x80` is set from `client+0x190` only at spawn
  phase 6, and the spawn machine is at **phase 3**. `client+0x190` (P) is filled, so the player object exists.

Phase 3 → 4 in the inlined tick (raw disassembly `0x067604f9..0x067605cf`; M = `[client+0xc8]`, P = `[client+0x190]`). All must pass:
- (a) if `dword M+0x3948 | dword M+0x3968` != 0: `FUN_091affc0([0x0d51c838], M+0x3930)` (walks a list under a mutex, calls
  `FUN_091afd80(entry, M+0x3930)` per entry);
- (b) if `byte M+0x392d` or `byte P+0x144`: `P->vtable[+0xc8]()`;
- (c) `FUN_0616ca40(P+0xe8, M, M+0x10, ...)`: returns 0 while an item of the list at `M+0x40` has `byte +0x30 == 0`
  (each item is resolved with `FUN_0615d9e0`, added to `M+0x38c0`, then marked done); 1 when all are done (list cleared);
- (e) `[0x0d4d9280]->vtable[+0x40]()`.
Then phase 4 → 5: `P->vtable[+0xd0]()`. Phase 5 → 6 → `client+0x80 = P`.
None of these reads a known #1 site or profile flag directly. Next probe reads the data behind (a), (b), (c) and the vtables/targets
of (b), (e) and phase 4.

## Console run 424 (commit `6c76cd4`, 2026-10-10): phase 3 sub-conditions

Read in the log (state 9 at +67.6 s, probe at +70 s, constant for 10 min):
```
listener 1 items: [+0x78] = Ghidra 0x10a8f90 on 197 item(s) (mov al,1 ; ret)
client +0x80 = 0, client +0x190 = 0x1200012e60, spawn phase = 3
(a) M+0x3948 | M+0x3968 = 0                 -> (a) not evaluated
(b) M+0x392d = 1, P+0x144 = 1                -> (b) evaluated: P vtable 0x0c56f570, [+0xc8] = 0x06756b10
(c) M+0x40 list items = 0, not done = 0      -> (c) returns 1
(e) [0x0d4d9280] vtable 0x0c7c89a8, [+0x40] = 0x0a0a4b40
phase 4: P [+0xd0] = 0x06756b30
```
- Listener 1 always accepts (all 197 items). **Listener 0 is the one refusing** (`client+0x80 == 0`).
- (a) skipped, (c) passes (empty list, no unresolved item to dump). **The blocker is (b) or (e).**

Raw disassembly of the targets (read in the eboot):
- (b) `0x06756b10`: `return byte[0x0d2fc077] != 0 || byte[0x0d2fc075] == 0`.
- (e) `0x0a0a4b40`: `return dword[gate + 0xff24] == 2` (gate = `[0x0d4d9280]`).
- phase 4 `0x06756b30`: `jmp [[0x0d4d9280]]->vtable[+0x38]`.
- None of them is a #1 site (`0x02ef11d0`, `0x035a2bc0`, `0x035a2c00`, `0x02ef0480`, `0x02f2a900`) nor calls one directly.

Flags `0x0d2fc074..77` = global `0x0d2f43f0` + `0x7c84..0x7c87`. Writers (RIP-relative and struct-relative byte scan):
- reset to `74=0, 75=1, 76=1, 77=0` by the player unload `FUN_06757020` (`0x06757534`) and by the state 22 handler `FUN_06767140`;
- `77 = 1` at `0x0675b946` (`mov byte [r8+0x7c87], 1`); `75 = 0` at `0x06759f6b`, `0x0675b89c`, `0x0675bc6f`, `0x0675c434`.
  These sites are in code Ghidra did not put in a function (`0x06759000..0x0675c500`).
Deduced: after our level change the flags are back to `75=1, 77=0`, so **(b) fails until one of those sites runs**.
(e) not decided. Next probe reads the flags, `[gate+0xff24]` and the phase 4 target.

### Static follow-up on (e) and (b) (2026-10-10)

(e) gate `[0x0d4d9280]` (read in the eboot):
- Written at `0x0a0d9b58` (in `FUN_0a0cff40`, engine init): `obj = alloc(...)`, `[0x0d4d8b18] = obj`, **`[0x0d4d9280] = obj + 0x40`**
  (secondary base). Also written in `FUN_0a0da250` (`0x0a0daa3d`). `0x0d4d8b18` sits next to the level registry pointer `0x0d4d8b48`.
- Gate vtable `0x0c7c89a8`: slots `+0x38` `0x0a0a4b20`, `+0x40` `0x0a0a4b40` (= `dword [this+0xff24] == 2`), `+0x48` `0x0a0a4b90`.
- State field `obj+0xff64` (= gate `+0xff24`): set to 1 at `0x0a0a3abf`, 5 at `0x0a0a3e20`, 0 at `0x0a0a3e68`, 4 at `0x0a0a49e1` and
  `0x068ed271`, **2 at `0x0a0a55a3`** (after swapping in a new object at `+0xff50` and clearing `+0xff69`). Code around it is not in a
  Ghidra function.
- PC `loading_screen::prepare` (`Extension/World/loading_screen.cpp`): reads `[[client+0x558]+0x20]`, checks it is a `RimeLoadScreen`
  (`loading_screen::screen_vtable` PC `0x65a75f0`) and only records which widget to show for a custom map. It gates nothing.
  Whether the PS4 gate is the load-screen system is **not established** (no type name reachable from it; the only load-screen strings
  are `DataManagerAllowChunkLoadsWhileLoadScreenActive`, `LoadScreenConfig`, `RimeLoadScreenExitReason_*`).

(b) baseline:
- PS4 strings `ClientState_WaitingForBaseline`, `ServerControlObjectBaselineStateCount`, `ClientControlObjectBaselineStateCount`,
  `ShareBaselinesAcrossConnections` (engine replication). The state 19 handler `0x06766f50` reads the same two bytes as (b).
- `reference/ReSkate`: nothing touches the native baseline. `Extension/Multiplayer/Net/delta_codec.cpp` "baseline" is ReSkate's own
  network protocol. ReSkate never writes the native equivalents of `0x0d2fc074..77` during a local level change.

Script `scripts/ghidra/RsCreateSpawnFunctions.java` (GUI Script Manager): creates the missed functions in `0x06759000..0x0675c600`
and `0x0a0a3000..0x0a0a6000` (every `push rbp; mov rbp,rsp` after padding) and names the four leaf functions.

## Console run 425 (commit `606659d`, 2026-10-10): (b) blocks

Read in the log (state 9 at +41.6 s, probe at +60 s):
```
flags 0x0d2fc074..77 (u32) = 0x00000100 -> byte 74 = 0, 75 = 1, 76 = 0, 77 = 0
[gate+0xff24] = 2, gate [+0x38] = 0x0a0a4b20
(a) skipped, (c) empty, P+0x144 = 1, M+0x392d = 1, spawn phase 3, client +0x80 = 0
```
- (e) passes (`== 2`). **(b) fails**: `byte 77 == 0` and `byte 75 == 1`. This is what holds spawn phase 3, hence `client+0x80 == 0`,
  hence listener 0 refusing 9 → 10.

Who sets byte 77 (read in the eboot, raw disassembly): `FUN_0675b8d0` (function start found by prologue scan; not a Ghidra function),
a message handler of the global object `0x0d2f43f0` (vtable slot DATA `0x0c7b18b0`). It switches on the message type `dword [msg+0xc]`;
for type **`0x0d70a518`** it sets `byte [obj+0x7c87] = 1` (`0x0675b946`) if `dword [msg+0x40] == dword [ctx_sys+0x4c]`
(ctx_sys = `[obj+0x22d8] + [0x0d242cc0]`, present if byte `+0x50`). The same function writes byte 75 = 0 for other message types
(`0x0675bc6f`, `0x0675c434`, `0x0675bf22` sets 75 = 1). `0x06759f6b` (`75 = 0`) is in `0x06759e00`, `0x0675b89c` in `0x0675b690`
(vtable slot DATA `0x0c7b1880`).
Message `0x0d70a518`: category `0x67772b37`, records `0x0af75f50`, `0x0af75f60`, `0x0af76050`, `0x0af760d0`, read by `FUN_069b3f10`,
`FUN_069b3fa0`, `FUN_069bd810`, `FUN_069bff10` (senders or receivers, not decompiled yet); inline `movabs` of the record at
`0x06825874` and `0x0682f6d1` (outside Ghidra functions).
Deduced: the client waits for message `0x0d70a518` with the matching id (probably from the local server's replication). Next: decompile
the four functions reading its records, find who sends it on the server side and what that sender waits for.

### Baseline handshake (static, 2026-10-10)

Read in the eboot (raw disassembly, Ghidra decompiler where the function exists). Message ids are `dword [msg+0xc]`, category
`0x67772b37` at `+0x8`; level id `dword [msg+0x40]` is compared with `dword [ctx_sys+0x4c]`.

Message `0x0d70a518` is **not** the baseline:
- `FUN_069b3f10` (clone, copies `+0x40`), `FUN_069bd810` (factory), `FUN_069b3fa0` (static registration): type plumbing only,
  0x48-byte message, vtable `0x0c7d3d50`. `FUN_069bff10` not decompiled (MCP timed out on it).
- Sender A, `FUN_06825180` (`0x0682586e`): the server **level teardown**. It broadcasts the message with the current id to the
  connection list `[[0x0d30ce60]+0x18]+0x45a8..0x45b0` (`0x0684bbd0`), then clears the server state and sets `ctx_sys+0x4c = 0`.
- Sender B, server dispatcher `FUN_0682f1d0` (slot DATA `0x0c7bce28`), case `0x374c6ead` (`0x0682f6cb`): reply when the
  client's level id **does not match** the server's.
Deduced: `0x0d70a518` = "your level id is stale / level unloaded". Byte 77 = 1 is the stale path, not the expected one.

Normal path for (b), **byte 75 = 0**, client handler `0x0675b8d0`, message `0x29a75d1a` (id must match):
- `byte [msg+0x51] != 0` -> `word [obj+0x7c85] = 0` (75 = 76 = 0) at `0x0675bc6f`;
- else 76 = 0, walk the 0x38-byte entries at `[msg+0x48]`, then at `0x0675c410`: if 75 != 0 and `dword [obj+0x7c80] == 0`,
  75 = 0 (`0x0675c434`).

Sender of `0x29a75d1a`: `FUN_06828f60(server_ghost_mgr, connection)` (`0x06829667`; batched path `FUN_0682c160`, `0x0682d169`).
It collects the ghosts relevant to the connection (`[conn+0x640]+0xd9c` = player index bit), moves the connection from the
waiting set `+0x7cb8` to the done set `+0x8930`, and when there is nothing to replicate sends one empty message with `+0x51 = 1`.

Server ghost manager = global **`0x0d302680`** (`lea` at `0x06823ce8`; `+0x7cb8` = `0x0d30a338`, count `+0x7cc4` = `0x0d30a344`,
`+0x893c` = `0x0d30afbc`, all cleared by the teardown `FUN_06825180`; context `+0x22d8` = `0x0d304958`, used by sender A).
Client ghost manager = global `0x0d2f43f0` (context `0x0d2f66c8` = `+0x22d8`).

Request `0x374c6ead` ("ready for baseline", id = client ghost context `+0x4c`), sent to `[[ctx + [0x0d2fe418]]+0x58]->vtable[+0x160]`:
- by `FUN_06758490` (client ghost manager slot DATA `0x0c7b1898`; also `FUN_0615a230`, `FUN_0615b080`), caller unknown;
- by the client message handler `FUN_06767ea0` (slot DATA `0x0c7b1ab0`, called from `FUN_02ab6f90`), message category
  `0x8fd32fea` type `0xc8835e11` when `byte [[msg+0x18]+0x2c] == 0`: it first copies `[[msg+0x18]+0x38]` into the client
  `ctx_sys+0x4c`, sends the request, then sets **client state 19** (`ClientState_WaitingForBaseline`).
Server side, `FUN_0682f1d0` case `0x374c6ead` with matching id: adds the connection to `+0x7cb8`; if `qword [mgr+0x21b8] != 0`
sends at once (`jmp FUN_06828f60` at `0x0683127a`). Otherwise `FUN_06823440` (slots DATA `0x0c591480`, `0x0c7bcc38`), a state
machine on `dword [rsi+0x3980]` (jump table `0x0af70fe0`), sends to every waiting connection in its **case 3** (`0x06823d06`,
case 3 -> 4 at `0x06823fcc`). It reads `rsi+0x392c` like the client spawn phase reads `M+0x392d` / `M+0x3930`.
Deduced (not proven): `rsi` = M = `[client+0xc8]`, `M+0x3980` = server phase, `M+0x3978` = client spawn phase.

Deduced chain: client sends `0x374c6ead` with the new level id -> server queues it -> server phase 3 (or `+0x21b8`) sends
`0x29a75d1a` -> client byte 75 = 0 -> (b) passes -> spawn phase 4..6 -> `client+0x80` -> listener 0 accepts 9 -> 10.
Our flow goes 14 -> 5 -> ... -> 9 and never reaches state 19, so the request may never be sent, or be sent with a stale id.

Probe added (read-only, state 9): `M+0x3980`, level id of both ghost contexts, server `+0x7cc4`, `+0x893c`, `+0x21b8`,
client ghost `+0x7c80`.

## Console run 426 (commit `b0cafca`, 2026-10-10): baseline handshake values

Read in the log (state 9 at +41.1 s, probe at +60 s, no later change logged):
```
flags 0x0d2fc074..77 = 0x100 (75 = 1, 77 = 0), spawn phase 3, client +0x80 = 0, [gate+0xff24] = 2
server phase M+0x3980 = 0
client ghost level id = 1, server ghost level id = 1
server: waiting for baseline (+0x7cc4) = 0, with baseline (+0x893c) = 1, +0x21b8 = 0x102e9a9830 (!= 0)
client ghost +0x7c80 = 1
```
Deduced:
- Ids match (1 = 1): a request `0x374c6ead` now would not get the stale reply `0x0d70a518`.
- The server counts one connection as already served and none waiting: no new request reached it after our level change
  (or it was served before the player unload reset byte 75). The level id did not change across the change (1).
- `+0x21b8 != 0`: a matching request is answered at once (`jmp rs_server_ghost_send_baseline`, `0x0683127a`).
- `+0x7c80 = 1`: only the final batch (`msg+0x51 != 0`, `0x0675bc6f`) can clear byte 75, not the end-of-entries path.
- `M+0x3980 = 0` while the client is at spawn phase 3: either `rsi` of `FUN_06823440` is not M, or the server phase machine
  does not run in our flow. Not needed if `+0x21b8` sends at once.

### Test B: request_baseline (code only, not tested)

Opt-in `request_baseline=1`. From the client_tick hook, once, when state 9, spawn phase 3, byte 75 = 1, byte 77 = 0 and both
ghost level ids are equal: checks the 139 bytes of `0x067584e8..0x06758573` (message build and send in
`rs_client_ghost_request_baseline`), then sends the same 0x48-byte `0x374c6ead` message with the client ghost level id through
`[[ctx + [0x0d2fe418]] + 0x58]->vtable[+0x160]` (ctx = `[0x0d2f43f0 + 0x22d8]`). Skips `FUN_0615a230` / `FUN_0615b080` and
the write of `0x0d2fcd90`. Expected if the chain is right: server answers `0x29a75d1a` with `+0x51 = 1`, byte 75 = 0,
spawn phase 4..6, `client+0x80 != 0`, state 10.

## Console run 427 (commit `01aadf2`, 2026-10-10): test B fired on the splash, not after the level change

Read in the log:
```
+20359 ms client state 9 (Splash)
+20359 ms request_baseline: level id 1, flags 0x10100, sender 0x1046d0f950 send Ghidra 0x677f8f0
+20360 ms request_baseline: returned, flags now 0x10100
+20479 ms client state 10 (Splash), then 12, 13, our level_request, 14 -> 5 -> 7 -> 8 -> 9 at +41178 ms
+60013 ms state 9 (Root): flags 0x100, spawn phase 3, waiting 0, with baseline 1, ids 1 / 1 (same as run 426)
```
- The bytes check passed (no MISMATCH line); the send returned without crash.
- On the splash state 9 the flags were already `74=0 75=1 76=1 77=0` with spawn phase 3, so the one-shot request was used
  there. Splash went on as in earlier runs (state 10 after 120 ms). Nothing was sent at the blocked Root state 9.
Deduced: the splash state 9 also starts with byte 75 = 1 and leaves it without our help, so it is not a sign of a block.
Fix: test B now only runs at state 9 after our level request, not on the splash.

## Console run 428 (commit `00cb92a`, 2026-10-10): request sent after the level change, no effect

Read in the log:
```
+42384 ms client state 9 (Root)
+42385 ms request_baseline: level id 1, flags 0x10100, sender 0x104b4ae120 send Ghidra 0x677f8f0
+42385 ms request_baseline: returned, flags now 0x10100
+60012 ms flags 0x100, spawn phase 3, client +0x80 = 0, waiting 0, with baseline 1, ids 1 / 1, client ghost +0x7c80 = 1
(no change until the watcher stops at +600 s)
```
Deduced: same end state as run 426 (without the request). Byte 76 goes 1 -> 0 in both runs, so a baseline batch
`0x29a75d1a` does arrive after the level change (76 = 0 at `0x0675bcbc`). Byte 75 then stays 1 because the pending counter
`[mgr+0x7c80]` is 1, not because the baseline is missing. Test B is not the fix.

### Pending ghost counter `[client ghost mgr + 0x7c80]` (read in the eboot)

- `+1` at `0x0675bf1c` (baseline entry loop of `0x0675b8d0`, message `0x29a75d1a`): for a ghost with entry `+0x50 != 0`,
  ghost `+0x74 != 1` and bit `0x02` of ghost `+0x78` clear, sets the bit and `byte 75 = 1`.
- `-1` with the bit cleared at `0x0675b6ad` (`0x0675b690`, client ghost manager slot DATA `0x0c7b1880`, args mgr, ghost, edx),
  `byte 75 = 0` when it reaches 0 (`0x0675b89c`); and at `0x06759f36` (`0x06759e00`, which also builds message
  `0x9584dd06`, vtable `0x0c7d3e10`), `byte 75 = 0` at `0x06759f6b`.
- `= 0` at `0x06758015`, `0x067581cb` (reset).
- Ghost lookup `FUN_0615c5a0` / `FUN_0615a9f0`: 5 trees at `mgr+0x28 + k*0x30` (root `+0x38`), node key u16 `+0x20`,
  ghost `+0x28`; ghost id u16 `+0x14`, kind `+0x10`, type `+0x94` (`0xbbf` special-cased), owner `+0x80`.
Deduced: one ghost created or updated by the post-change baseline never got its "ready" callback (`0x0675b690`).
Probe added: walk the 5 trees once at state 9 and log the ghosts with `+0x78 & 2` (fields, 0xc0 bytes, strings).

### Who decrements `[mgr+0x7c80]` (static, 2026-10-10)

Read in the eboot:
- Client ghost manager vtable = **`0x0c7b17c0`** (`lea` at `0x06757fe0`, next to the `+0x7c80 = 0` reset at `0x06758015`).
  Slots: `+0x80` = `FUN_06759aa0` (`0x0c7b1840`), `+0xc0` = `0x0675b690` (`0x0c7b1880`), `+0xd8` = `rs_client_ghost_request_baseline`
  (`0x0c7b1898`), `+0xf0` = message handler `0x0675b8d0` (`0x0c7b18b0`).
- Slot `+0xc0` (`0x0675b690`) is called by `FUN_0615dd70` (ghost update pass; callers `FUN_061681d0`, `FUN_06762c50`,
  `FUN_0683cbb0`) only when a ghost of tree 0 has no reference left (`+0x18 + +0x1c == 0`), just before removing it. It is a
  "ghost released" callback, not "ghost ready".
- The other decrement, `FUN_06759e00` (clears bit `0x02`, sends `0x9584dd06`), is called by:
  - slot `+0x80` `FUN_06759aa0(mgr, ghost list)`: when `[0x0d2fce30]+0x80 != 0` and `[0x0d2fce30]+0xc4 == 13`, ghosts with
    `+0x6c == 1`, `+0x78 & 0x20` and parent kind 3 go to the deferred set `+0x7d00` (count `+0x7d20`) instead; the rest go
    to `FUN_06759e00`;
  - `FUN_06758c70` (callers `FUN_06763cb0`, `FUN_068a1bf0`): drains the deferred set one ghost at a time, only while
    u16 `+0x8988 == 0xffff`, and sets `+0x8988` to that ghost id.
- `FUN_0615dd70` creates the entity (`FUN_083dcb00(mgr[0x45d], ...)` -> ghost `+0x90`, bit `0x08`, tree 5 at `+0x118`)
  unless: resource check `FUN_083e0d70(mgr[0x45d], ghost+0x48)` when `+0x24 != 0 && +0x50 != 0`; parent `+0x34 != 0xffff`
  not resolved in `+0x38`; parent kind > 3 or flagged; `+0x74 == 0 && +0x6c == 1` and `+0x30` in the set `0x0d24b120`.
- Loadout: `rs_init_starter_loadout` `0x04121630` has only a DATA xref (`0x0cd662e0`); `0x02ef0480` is reached only from
  `rs_flow_async_prepare_character` and its adapter. None of them is on the paths above.
Deduced: the paths to the decrement are ghost-manager code only. A skater waiting for its outfit could still block
inside the entity creation (`FUN_083dcb00`) or the resource check; not established. `[0x0d2fce30]` is probably the client
(fields `+0x80` player, `+0xc4` state); the probe checks it.
Probe extended: trees 0..5, creation fields of each pending ghost, deferred count `+0x7d20`, `+0x8988`, `[0x0d2fce30]`.
Tree walk guards: one walk, <= 4096 nodes per tree, node readable before use, cycle check, stop and log at the first
inconsistency.

## Console run 429 (commit `5c63d52`, 2026-10-10): the pending ghost is the BAM_LevelRoot level ghost

Read in the log (state 9 Root at +37.8 s, probe at +60 s):
```
pending ghost (tree 1) and (tree 5): 0x102bcd83a0 vtable Ghidra 0xc7b1cc8, id 0x1, kind 1, refs +0x18 = 0 +0x1c = 1,
  +0x24 = 0x5db796e1, +0x30 = 0x26b1bc60, parent id 0, parent +0x38 = 0x102bcd7ec0, +0x50 = 0, +0x6c = 1, +0x74 = 0,
  +0x78 = 0x0a, entity +0x90 = 0x3fb6365f, type +0x94 = 6, ghost +0x8 -> 'levels/game/BAM_LevelRoot/BAM_LevelRoot'
client ghosts walked: 3, pending: 2 shown (the same ghost, in trees 1 and 5)
deferred +0x7d20 = 0, in progress +0x8988 = 0xffff, [0x0d2fce30] = our client
flags 0x100, spawn phase 3, client ghost +0x7c80 = 1
```
No walk inconsistency was logged.
Deduced: one ghost only, the **BAM_LevelRoot** sub-level (`lm_level` of our request), child of ghost 0 (probably Root).
It was created (bit `0x08`, entity handle `+0x90`) but never moved from tree 1 to "ready", so `FUN_06759e00` never
decremented `+0x7c80`. Not the skater; the deferred set is empty.

### Tree 1 -> ready: `FUN_0615f6d0` (static)

For each ghost of tree 1 (`mgr+0x58`), in order; any failure leaves it in tree 1 for the next pass:
1. refs `+0x18 + +0x1c == 0` -> released (not our case, `+0x1c = 1`);
2. `FUN_083ddea0(mgr[0x45d], ghost+0x90, ..., ghost+0xa0)` must return true (entity state from the resource side);
3. if `+0x74 == 0`: no other ghost with the same `+0x24` in `mgr+0x21f8` that is kind > 3 or flagged;
4. slot `+0xe0` = `FUN_0691ec60(mgr, ghost)` must return true;
5. if `+0x74 == 0`: slot `+0x60` = `0x060da1e0` (`mov al,1; ret`, always true);
then the ghost goes to the ready list and slot `+0x80` (`FUN_06759aa0`) -> `FUN_06759e00` -> `+0x7c80 - 1`.
`FUN_0691ec60`: returns 1 unless `+0x74 == 0 && dword [mgr+0x22e0] == 1` and `FUN_0691ece0(mgr, ghost) != 0`
(lookup of `+0x24` in `mgr+0x2228`, then the type table `0x0d47d070[+0x94]`); then
`sys = [0x0d3a5c80 + 8 * ctx[[0x0d10e1a8]]]` (index 0 or 1) and the result is `sys->vtable[+0x88](sys, x)` when
`sys->vtable[+0x80]()` is true.
Not decided: which of (2) and (4) holds the BAM ghost. Next probe: `mgr+0x22e0`, the index, `sys` and its slots `+0x80`/`+0x88`.

### BAM_LevelRoot in the 1.25 data, and the next test (2026-10-10)

Read in the files (no change made):
- `game/Base/Image0/Data/Gen4b/levels/game/bam_levelroot/` has `bam_levelroot.toc` (2.9 MB) and `buildkitperftests.toc`;
  `game/Update/Image0/Data/Gen4b/levels/game/bam_levelroot/bam_levelroot.toc` (6.6 MB) overrides it in 1.25.
- The toc starts with `00 d1 ce 01` (obfuscated Frostbite toc): bundle names are not readable in clear, so the content
  was not checked.
- The level registry at runtime already lists `levels/game/BAM_LevelRoot/BAM_LevelRoot` (run 425 log).
Deduced: BAM_LevelRoot exists in 1.25; "missing sub-level" is not the cause. Missing bundles inside it are not excluded.

ReSkate PC (reference/ReSkate): BAM = the main open-world map San Vansterdam (`World/world_names.h:20`, travel id
`location_bam` "San Van Downtown", `World/location_travel.h:25`). Its `bam_levelroot` toc also holds shared assets:
skater skeleton (`Build/20260929/skater_skeleton.h`), `bam_coregameassets`, UI textures (`ui_textures.h`).

Build after `7e47051`:
- `lm_level=bam|none` in config.ini (default bam): `none` loads Root alone (`+0x20 lm_level` left empty).
- Probe of the two open conditions for each pending ghost: (1) entry of `ghost+0x90` in `[mgr+0x22e8]+0x38` and its
  `byte +0x7e & 1`; (2) `mgr+0x22e0`, `ghost+0x24` in `mgr+0x2228`, the index, `sys` and its slots `+0x80`/`+0x88`.
  Lookups replay the eboot's lower bound (key at node `+0x20`, unsigned compare; the eboot compares the res key signed).

## Console run 430a (commit `2efa6b0`, lm_level=none, 2026-10-10): Root alone gets past state 9

Read in the log:
```
+21698 ms level_request: Levels/Game/DingoLevel_Root/DingoLevel_Root + (no lm_level), flag 1
+21791 ms state 14, +21863 5, +28877 7, +30040 8, +40732 9, +40884 10, +41040 12, +41407 13 (Root, lm '')
```
No state 9 probe output (the watcher starts at +60 s, the client had left state 9). No later state change until +600 s.
Deduced: the state 9 block of runs 425..429 comes from the BAM_LevelRoot sub-level ghost; Root alone reaches state 13 like
the splash. What the screen shows at state 13 is not in the log.
User report for run 430a: the screen stays black with the skate logo (loading), as before.
Deduced: Root alone only holds sub-levels; with no world sub-level there is nothing to show. ReSkate PC loads Root + BAM
for the menu (`queue_menu_bam`), so BAM is needed and its pending ghost is the real block.
Registry in 1.25 (run 430a log): SDM_INT_001, BAM_LevelRoot, Splash, Isle_Of_Grom, Root, FTUE_Island, SDM_INT_002.

Next build: `lm_level` also accepts any asset path of the registry (case-insensitive, as the game compares); an
unregistered path is logged and nothing is requested. Planned: FTUE_Island and Isle_Of_Grom, to see whether the
pending-ghost block is BAM-specific or common to sub-levels.

## Console run 430b (commit `2efa6b0`, lm_level=bam, 2026-10-10): condition (1) fails for the BAM ghost

Read in the log (state 9 Root at +40.9 s, probe at +60 s):
```
pending ghost 0x102bcd9da0 (trees 1 and 5), 'levels/game/BAM_LevelRoot/BAM_LevelRoot', entity +0x90 = 0x3fb6365f, +0x78 = 0x0a
(1) entity 0x3fb6365f in res 0x102e4d3880: NOT FOUND
(2) mgr +0x22e0 = 0 (checked if 1), +0x24 in mgr+0x2228: found (0x102ba2fd20), index 0, sys 0x104b6f0820
    vtable Ghidra 0xc865e90, [+0x80] Ghidra 0x7d47b10, [+0x88] Ghidra 0x7d47b20
flags 0x100, spawn phase 3, +0x7c80 = 1
```
Deduced:
- (2) passes: `FUN_0691ec60` returns 1 when `mgr+0x22e0 != 1` (it is 0).
- (1) fails: `FUN_083ddea0` finds no entry for the entity handle in `[mgr+0x22e8]+0x38`, so it returns false and the ghost
  stays in tree 1. Caveat: our lookup replays the eboot's lower bound with an unsigned compare (eboot: signed int); the
  key is positive, so the result should match, but an empty or misread tree would also give NOT FOUND (tree size not logged).
- The entity handle came from `FUN_083dcb00` at creation (`+0x90`), but the resource side has no (or no longer an) entry
  for it: the BAM sub-level content was never registered/loaded there.

## Run 431: lm_level=FTUE_Island

Read in the log (commit 7e49543, artifact 431):
- request `Levels/Game/DingoLevel_Root/DingoLevel_Root` + `levels/game/DingoLevel_FTUE_Island/DingoLevel_FTUE_Island`, flag 1;
- states 14 -> 5 -> 7 -> 8 -> 9 (+37457 ms) -> 10 (+52910 ms) -> 12 -> 13 (+53908 ms);
- no state 9 probe output (state 9 lasted about 15 s, then passed).

Deduced: the sub-level ghost blocking at state 9 is specific to BAM_LevelRoot.
FTUE_Island goes through the same request path and reaches state 13.
Next: same test with Isle_Of_Grom.

Screen (user, run 431): still the black screen with the skate. logo and "Chargement...",
as with Root alone (run 430). State 13 is reached, but the loading screen stays up.

## Run 432: lm_level=Isle_Of_Grom

Read in the log:
- request Root + `levels/game/DingoLevel_Isle_Of_Grom/DingoLevel_Isle_Of_Grom`, flag 1;
- states 14 -> 5 -> 7 -> 8 -> 9 (+37278 ms), still at 9 at +60 s;
- one pending ghost (trees 1 and 5): name `levels/game/DingoLevel_Isle_Of_Grom/DingoLevel_Isle_Of_Grom`,
  id 1, type +0x94 = 6, +0x78 = 0xa, entity +0x90 = 0x7f1d1a5f;
- condition (1): entity 0x7f1d1a5f in res 0x102e4d3880 NOT FOUND; condition (2) passes (mgr+0x22e0 = 0);
- +0x7c80 = 1, flags 0x0d2fc074..77 = 0x100, spawn phase 3, client +0x80 = 0.

Deduced: the block is not specific to BAM. BAM_LevelRoot and Isle_Of_Grom block the same way
(sub-level ghost, entity missing from the resource manager). FTUE_Island is the exception and passes.
Open question: what differs for FTUE_Island (its entity is found, or no sub-level ghost waits for it).

## Resource manager [mgr+0x22e8] is the bundle manager (static)

- FUN_083dcb00(res, desc) (called at 0x0615e9b1 by FUN_0615dd70 when a ghost is created; result stored in ghost +0x90):
  - key = djb2 of the name, lowercase (seed 0x1505, `h*0x21 ^ c`), xor `[0x0d4a33b4 + 4*desc[+8]]`;
  - looks the key up in the tree res+0x38 (root +0x48, int key +0x20, signed compare);
  - found: refcount +0x3c += 1; not found: new node (name +0x28, refcount +0x3c = 1, id u16 +0x44 from
    FUN_08450000, +0x7e &= 0xf8 so not ready), count +0x58 += 1;
  - first reference with byte res+0x34 set: schedules a job named "bundleManager" (string built inline);
  - returns 0 (no node) only on the early reject path (LAB_083dd4a6).
- Callers: FUN_02d06f40, FUN_0615dd70, FUN_06303ae0, FUN_0676b190, FUN_04020100 (x2), rs_server_level_phase_tick.

Deduced: the sub-level ghost's +0x90 (0x3fb6365f BAM, 0x7f1d1a5f Isle) is non-zero, so FUN_083dcb00 did insert a
bundle node for it. The NOT FOUND of runs 430b and 432 came from our probe: tree_find compared keys unsigned while the
tree is ordered signed. Fixed (tree_find is_signed). Most likely the node exists with +0x7e bit 0 clear (bundle not
loaded yet): to confirm on console.

## Run 433: Isle_Of_Grom, signed tree probe, tick probe

Read in the log (commit 5d0b051, artifact 433):
- state 9 at +36987 ms, still there at +60 s; first tick probe: +0x7c80 = 0, flags 0x10100, 1 ghost;
  from +37995 ms: +0x7c80 = 1, flags 0x100, sub-level ghost pending (entity 0x7f1d1a5f);
- condition (1): entity 0x7f1d1a5f FOUND at res entry 0x102e4d39a0, id +0x44 = 6, +0x7e = 0xfa, unchanged in 46 probes;
- entry dump: +0x20 key 0x7f1d1a5f, +0x28 name, +0x3c refcount 2, +0x44 bundle id 6, +0x48 = 0, +0x50 = 0,
  +0x70 = 3, +0x78 = 0x1d1cbae1 (= ghost +0x24), +0x7c/+0x7d = 0xfe, +0x7e = 0xfa (bit 0 clear, bit 1 set).

## Bundle manager update and load scheduling (static)

- FUN_083de080 (update): for each node, if +0x48 != 0 (load handle) and the handle top byte is 0x08 (done) or
  vtable[_DAT_0d4a40c0 + 0x88/0x98] says done: +0x7e |= 1 (ready), clears bit 1 (0xfd), +0x48 = 0, count +0x1b20c -= 1.
  +0x50 is the matching unload path (clears bit 2). Nodes with +0x48 == 0 and +0x50 == 0 are skipped.
  Then FUN_083de6c0 (or the "bundleManager" job when byte +0x34 is set).
- FUN_083de6c0 (scheduler): node with (+0x7e & 6) == 0, refcount +0x3c != 0, not ready: if its parent bundle
  (u16 +0x84, looked up in +0x12120) is not loaded yet, wait; else put it on the load list. Load list (at most
  0x40 - [+0x1b20c]): +0x7e |= 2, +0x1b20c += 1; then for each: obj = new (vtable 0x0c89e790, 0x88 bytes),
  FUN_08451450(obj, [0x0d4a33c0], [0x0d47d008], id, &name, 1, 0, 0); on success +0x48 = [0x0d4a40c0]->vtable[+0x48](obj, prio),
  on failure +0x48 = 0.
- FUN_08451450: for each name, [0x0d47d008]->vtable[+0xd8](..., [0x0d4a33c0], name); returns false when it gives null.

Deduced: bit 1 set with +0x48 == 0 is the failure path of FUN_08451450: the bundle was scheduled, its open by name
returned null, and nothing ever retries (FUN_083de080 skips the node, FUN_083de6c0 skips it as bit 1 is set).
The bundle loader cannot open the Isle_Of_Grom bundle (BAM most likely the same, to confirm), while FTUE_Island opens.
Next: what [0x0d47d008]->vtable[+0xd8] looks the name up in (superbundle/catalog, install chunk), and why
Isle_Of_Grom and BAM_LevelRoot are absent from it.

## Bundle open by name: only in mounted superbundles (static)

- [0x0d47d008] is set by FUN_08450300, called once from FUN_08442a10, which builds the object with vtable 0x0c89be08
  (base 0x0c89c7c0) and magic +0x234 = 0x9c327aff. Cleared at shutdown by FUN_08c98980.
- vtable 0x0c89be08 slot +0xd8 (0x0c89bee0) -> FUN_0840b5f0(mgr, alloc, name): builds "<prefix>/<name>", then only
  if +0x234 == 0x9c327aff walks the mounted entries (+0x148..+0x150, each +0x68..+0x70 and the tables at +0x58) and
  looks the name up with FUN_0845a0f0. Returns a reader object (vtable 0x0c89c210) when found, null otherwise.

## Layout: level superbundles per install chunk (game data, read only)

`game/Update/Image0/Data/layout.toc` and `game/Base/Image0/Data/layout.toc`: DbObject after the 0x22c-byte header
(magic 00 d1 ce 01, signature/key), root object at 0x22c. Decoded with a throwaway parser (not in the repo).
- chunk `configurations/layout/initialinstallpackage` (id 340e66f41d1857a9dda47490af2fa39e), alwaysInstalled = True:
  superbundles buildkititems, customization, dingotiermanager, globals, items, dingolevel_ftue_island,
  dingolevel_root, dingolevel_splash, ui.
- chunk `configurations/layout/defaultinstallpackage` (id 5bdc6cd7c7c68958ea5642f1e578e2e2), alwaysInstalled = False,
  OverrideOptions AlwaysInstalled for iOS, Win32 and Android only (not PS4): superbundles bam_levelroot,
  dingolevel_isle_of_grom, dingolevel_sdm_int_001, dingolevel_sdm_int_002. Requires the initial chunk and the
  three defaultinstallpackage_<lang> chunks (01ae7035...b24b1808, ...b4461808, ...b54f1808).
- installGroups: DefaultInstallGroup = the 3 language chunks + defaultinstallpackage; InitialInstallGroup = the rest.

Deduced: the four sub-levels that block (BAM, Isle_Of_Grom; SDM untested) all sit in defaultinstallpackage, the ones
that pass (Root, FTUE_Island, Splash) in initialinstallpackage. On PS4 that chunk is not always installed: its
superbundles are mounted only once the game decides the chunk is available, and offline that never happens, so
FUN_0840b5f0 returns null for those bundles. On PC (Win32 override AlwaysInstalled) ReSkate never meets this.
Candidates for the decision: libScePlayGo (imported), and the online service type
`dingo.services.frostbite_assets.data.game.v1.FrostbiteInstallChunk` (string in the eboot). To trace next.
