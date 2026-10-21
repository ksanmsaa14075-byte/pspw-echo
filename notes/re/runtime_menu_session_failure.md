# Session-join failure on the splash menu (#6)

- Reference: `addr::runtime::menu_expression` (PC RVA `0x2d39900`) and its prefix in `runtime.h`. Level request
  machinery: `runtime::client_tick` `0x2e77190`, `local_level_request` `0x2e72bb0` (client vtable `+0x70`),
  `level_description_init/destroy` `0x5c6dcd0`/`0x50ddf0`, `hosted_level_selector` `0x2f60fe0`.
- ReSkate: `Runtime/menu_entry_hook.cpp`, `Engine/Game/UI/menu_entry.h`, `Runtime/level_requests.cpp` (`queue_menu_bam`),
  `Runtime/client_tick.cpp`.
- Status: **not found on PS4**. Confidence `à vérifier` for everything below the "PC" section.

## What ReSkate does (PC)

1. The client tick watches the current level. When the local splash level
   `levels/Game/DingoLevel_Splash/DingoLevel_Splash` is loaded, it sets `menu_splash_ready` and queues, once,
   a local load of `Levels/Game/DingoLevel_Root/DingoLevel_Root` + `levels/game/BAM_LevelRoot/BAM_LevelRoot`
   (San Vansterdam) through its request scheduler (`local_level_request`).
2. `menu_expression` (`0x142d39900`) is the generic executor of `void` expression graphs:
   reset if `[this+0x28]`, notify observer `[r9+0x28]`, `vtable[+0x10]` of `[this+0x10]`, execute (`0x142d39b60`),
   publish (`0x142d394d0`), `byte [this+0x28]=1`. 10 direct callers (`0x142d59658` … `0x142d6b235`).
   ReSkate hooks it. If the graph's compiled bytecode (`[graph+0x38]`) starts with the 40-byte header of
   `Flow_Splash/BC04A07_AG_CommandActionData_0_OnBegin` (the action that shows `ID_SESSION_JOIN_FAIL`):
   `47 88 a0 59 ff ff ff ff 08 00 00 00 ff ff ff ff 30 00 00 00 40 03 00 00 c9 05 00 00 d9 02 00 00 04 00 00 00 00 00 00 00`,
   it queues the BAM load instead of running the graph. Otherwise it forwards.

## What was tried on PS4 (1.25)

| Attempt | Result |
|---|---|
| Byte-shape search: function with `cmp byte [rdi+0x28],0` … `call [rax+0x10]` … `call [r+0x28]` … `mov byte [r+0x28],1` within 0xa0 B | 0 hits (different code shape or inlining) |
| PC callers of `menu_expression` (`0x142d594f0`, `0x142d5ace0`, `0x142d686e0`, `0x142d6adf0`) | internal UI-graph runtime: no Flow record, no vtable, no string |
| String anchors near PC `execute` `0x142d39b60` (`"NoExpressionInfoAvailable"`, `"NoExpressionRetailDebug"`) | present on PS4 (`0x0af6122a`, `0x0af61212`) but used in `FUN_064e8b40` (called from AMP code `0x02dae…`) and `FUN_064e4ea0` (debug callback). These do not match the PC executor shape. Not the target. |
| Level names (`DingoLevel_Splash`, `DingoLevel_Root`, `BAM_LevelRoot`) | game data, not in the eboot |

Why it is missing: probably inlining (the executor is small and hot), but a version difference in the UI runtime is
possible too. No evidence either way.

## Notes for later

- The detection itself is **data-driven** (bytecode header of a game asset), so it ports as is once a PS4 executor is
  found. The header must still be checked against the PS4 data (same RES expected, not verified).
- It is also unknown whether PS4 1.25 shows this dialog offline at all. Services are always registered on PS4
  (see `global_offline_online_enabled.md`), so the failure path may differ. **A console log at the splash screen is the
  cheapest next step** before spending more time here.
- Next leads, if needed:
  - map the client vtable (PC `engine::client_vtable` `0x60842c0`, tick `0x2e77190`, `+0x70` local level request)
    through a constructor that writes it;
  - or find the expression VM entry used by ReSkate's `execute_expression_contract` (also needed by the starter loadout, #7)
    and hook graphs there.

## Console test: the splash failure bytecode is in memory (2026-10-09, build run 391, artifact 399)

Setup: `patch_flow` (4 `getIsOnlineEnabled` adapters forced to false, all 4 written and read back this time), `watch`, `scan_menu`.
The game then shows "Impossible de rejoindre la session sélectionnée ... [-179151579915]" (number as typed by the user).
Log `logs/reskate_ps4_scan.log` (read-only scan of CPU RW regions outside the main module, 1979 regions, 934 MiB):

```
[+95723 ms] menu failure header FOUND at 0x1201867430, region 0x1200000000-0x1212c00000 prot 3 type 0
  64 bytes from 0x1201867420: 20 fb 1b 12 10 00 00 00 20 fb 1b 12 10 00 00 00 | 47 88 a0 59 ff ff ff ff 08 00 00 00 ff ff ff ff 30 00 00 00 40 03 00 00 c9 05 00 00 d9 02 00 00 04 00 00 00 00 00 00 00 | 04 00 00 00 18 00 0f 00
[+95723 ms] menu failure header FOUND at 0x1201868590, same region (same 16-byte prefix pattern: a0 fb 1b 12 10 00 00 00 twice)
```

- The 40-byte header of `menu_entry.h` (`menu_session_failure_header`) exists **twice** in one heap region, so the PC bytecode format matches the PS4 data
  (the RES asset layout is the same). It was already there at the first scan (+95 s): the exact time it was loaded is unknown.
- ReSkate reads the header at `bytecode + 0x10`, so the bytecode blocks start at `0x1201867420` and `0x1201868580`. The 16 bytes before the
  header are one repeated 8-byte value (`0x10121bfb20` / `0x10121bfba0`): pointer-like, not interpreted.
- The scan was stable (still 2 hits, 934 MiB, to +267 s): no further copies.
- Not done: finding the graph objects (`graph + 0x38` = bytecode pointer) and the code that executes them, i.e. the PS4 `menu_expression`.
  Next experiment (read-only): scan for 8-byte values equal to `0x1201867420` / `0x1201868580`, log the owning object address, its first qword
  (vtable, must fall in the main module) and 64 bytes; then Ghidra xrefs to that vtable's methods.

## Console test 2: who points at the bytecode (2026-10-09, artifact 401, `logs/reskate_ps4_ptr.log`)

Header found again at +95.7 s in the same heap region (new addresses: blocks `0x1201867420` / `0x1201868580`, header = block + 0x10), then 16 pointer candidates.
Layout deduced from the dumps (all values read in memory, interpretation = `probable`):

- **Block prefix.** The 16 bytes before the header are `[owner ptr][0x10]` repeated: `owner = 0x10121bf8a0` (block 1) and `0x10121bf920` (block 2).
- **Owner object** (`0x10121bf8a0`, `0x10121bf920`): first word `0xb905f98` = main module vtable, runtime `0xb905f98` = vaddr `0xb505f98` = **Ghidra `0x0c505f98`**.
  Layout: `+0x00` vtable, `+0x08` pointer `0x102c6417b0` (same for both), `+0x10` = 8, `+0x18` = block pointer, `+0x20` = `0x668` (block size,
  1640 bytes for block 1; block 2 `0x668` too), `+0x28` = block pointer again, `+0x30` = `0x1150`, `+0x38` = pointer to another object.
  This vtable `0x0c505f98` is a **generic blob/buffer class**: Ghidra shows more than 100 constructors referencing it (`FUN_0887a710`, `FUN_025fe540`, ...).
  It is *not* the UI graph class.
- **No PC-style graph found.** None of the pointers to the block start / header sits at `object + 0x38` of an object with a main-module vtable
  (PC: `graph + 0x38` = bytecode, `bytecode + 0x10` = header). So on PS4 the owning graph reaches the bytecode through the blob (or differently).
- **The pointers are in a 64 KiB region `0x7eede8000-0x7eedf8000` (ends at `0x7eedf8000`)**: very likely a **thread stack** (locals of a function that was working
  on both blobs), plus a pointer pair `[hdr0, hdr1]` at `0x800b8ccb0` (heap array), and two copies in the heap region near the blocks (`0x1201868540`, `0x12018696a0`).
- A textual copy of the bytecode exists in the same stack area: ASCII `"47 88 a0 59 ff ff ff ff 08 00 00 00 ..."` (hex dump of the asset).
- Not done: the PS4 executor (`menu_expression`) is still unlocated. No Ghidra comparison with PC `0x2d39900` possible yet.

Next read-only idea: for hits inside a stack-sized region, list the words around the hit that fall into the main module's code
(return addresses) to get the call chain of the function holding these pointers.

## PS4 `menu_expression` FOUND (static, 2026-10-09)

The earlier byte-shape search (0 hits) was too strict. A search of the text for `cmp byte [reg+0x28],0 ; je +8 ; mov rdi,reg ; call X` plus
`mov byte [reg+0x28],1` and `call [reg+0x10]` within 0xa0 bytes gives 13 functions; **10 of them call the same function `0x064e6ce0`**
(the PC "reset" `0x142d39730`), as the 10 PC callers do. The base one is a standalone function:

| Role | PC (RVA / VA) | PS4 (Ghidra) | Confidence |
|---|---|---|---|
| `menu_expression` | `0x142d39900` | **`0x064e6e60`** (`rs_menu_expression`) | `sûr` for the structure, see below |
| reset (`call` if `[this+0x28]`) | `0x142d39730` | `0x064e6ce0` (`rs_menu_expression_reset`) | `probable` (role + same 10 inline users) |
| execute | `0x142d39b60` | `0x064e60d0` (`rs_menu_expression_execute`) | `probable` |
| publish | `0x142d394d0` | `0x064e6270` (`rs_menu_expression_publish`) | `probable` |

First 32 bytes (unique in text, 1 hit; identical in the backported eboot):
- `0x064e6e60`: `55 48 89 e5 41 57 41 56 41 54 53 80 7f 28 00 4d 89 cc 49 89 cf 49 89 f6 48 89 fb 74 08 48 89 df`
- `0x064e6ce0`: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 18 49 89 fe 48 8b 7f 10 48 8b 07 ff 50 10 49 8b`
- `0x064e60d0`: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 38 48 8b 05 18 4f 53 06 49 89 f6 4c 89 c3 48 8b`
- `0x064e6270`: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec c8 00 00 00 4c 8b 25 75 4d 53 06 49 89 d6 48 89`

Decompiled `0x064e6e60(this, p2, p3, p4, p5, observer)` (Ghidra, System V):
```
if (this[5] /* +0x28 */) reset(this);
if (observer) (*(observer+0x28))(observer);
r = (*(this[2]->vtable + 0x10))();           // this+0x10 object, vtable slot 2
execute(this[1], this[4], p4, p2, r);         // this+8 (graph wrapper), this+0x20
publish(*this, this[4], r);
this[5] = 1;                                  // this+0x28
```
PC (objdump): identical sequence (`cmp [rcx+0x28],0` → call reset; observer `[r9+0x28]`; `[rdi+0x10]` vtable `+0x10`;
execute(`[rdi+8]`, `[rdi+0x20]`, ...); publish(`[rdi]`, `[rdi+0x20]`, r); `[rdi+0x28]=1`). Field offsets `+0x00 +0x08 +0x10 +0x20 +0x28` match.

Differences: the PC signature has 4 arguments (`context, inputs, outputs, observer`, values read through pointers `[rdx]`, `[r8]`); the PS4 one has 6
(`this, p2, p3, p4, p5, observer`, p2/p4 passed by value to execute, p3/p5 unused here). Which PS4 argument is which of the PC `inputs/outputs`
is **not established**. ReSkate takes the graph as `[context + 8]` = `this[1]` and reads `graph + 0x38` → bytecode, `bytecode + 0x10` → header.
The PS4 `execute` uses `graph + 0x58/0x60/0x68` (binding tables) and never `+0x38`: the `+0x38` field of the wrapper is **unchecked on PS4**
(and the pointer search found no object with a main-module vtable holding the bytecode at `+0x38`; the bytecode is held by a generic blob
object, `+0x18`/`+0x28`, see above).

PS4 callers of `rs_menu_expression`: `FUN_065347f0` (2 sites `0x06534996`, `0x06534b48`). The other 9 same-shape functions are other
instantiations of the template (`0x065146d2`, `0x0651577f`, `0x06515c02`, `0x06515f0b`, `0x065330a2`, `0x0653329e`, `0x0653348f`, `0x065370c4`,
`0x065372d5`, `0x06537534`), probably other result types.

Not yet known: which of these instantiations runs the `ID_SESSION_JOIN_FAIL` graph, and whether the wrapper reaches the bytecode through the blob.
Next read-only step on the console (needs a hook, not a pure read): log `this[1]`, 0x80 bytes of the wrapper and a header check on each call of `rs_menu_expression`.

## Console test 3: logging hooks on `rs_menu_expression` and `rs_menu_expression_execute` (artifact 405, user log, 2026-10-10)

Both hooks installed (trampolines logged: displaced 15 and 17 bytes, `jmp [rip+0]` back to function+15 / +17), no crash, game ran > 5 min on the
session-failure screen with `patch_flow` (4 adapters) active. Counters: `execute` ≈ 2 700 calls/s... (274 448 calls at +300 s), `rs_menu_expression` ≈ 400/s (118 914).
Only 20 distinct graphs go through `rs_menu_expression`; `execute` sees **> 180 distinct graphs** from at least 6 call sites (return addresses, Ghidra):
`0x064e6028` (inside `FUN_064e5f40`, the commonest), `0x064e6eb5` (`rs_menu_expression` itself), `0x064e763e` (`FUN_064e7500`), `0x0653710b`, `0x06537586`
(`FUN_06536640`), `0x0653499b` (`FUN_065347f0`), `0x065330d3`, `0x065332ce`, `0x065334c0` (`FUN_06532f70/06533160/06533340`).

Graph wrapper layout confirmed in every dump: `+0x00` vtable `0xbb8f860` (main module), `+0x38` bytecode block pointer, **`+0x40` bytecode size**,
`+0x58/+0x60` binding tables, `+0x68` often `0xa410ce0`. This matches the PC layout (`graph + 0x38` = bytecode).

**Candidate for the session-failure graph: `execute NEW graph #44`, wrapper `0x1011bc0c00`, `+0x38 = 0x12018b4ed0`, `+0x40 = 0x668`, called at +24 231 ms
from return address `0x058e6028` (Ghidra `0x064e6028`, i.e. through `FUN_064e5f40`, not through `rs_menu_expression`), args a3=0, a4=0x7eeb65f90.**
`0x668` is exactly the size of the two failure blocks found by the memory scan (`0x668`). Other graphs of similar size: `0x698`, `0x768`, `0x618` (not equal).
**But the hook's header test did not print `<== FAILURE HEADER` for it** (the check reads 40 bytes at `block + 0x10`); so either the header differs at execution time
(the `ff ff ff ff` fields may be fixed up later; the scan at +95 s saw them intact) or `#44` is another asset of the same size. Not resolved.

Next step proposals (not done): log the first 48 bytes at `+0x38 + 0x10` for every new graph (to compare with the header), and look at `FUN_064e5f40` (Ghidra was not
reachable when this was written).

## Console test 4: failure graph identified (artifact 413, commit `430d935`, user log, 2026-10-10)

Artifact 410 (48 bytes of the `+0x38` block per new graph) showed that graph `#44` is **not** the failure graph: its block has the same layout
(`hash, -1, count, -1, offsets…` at block `+0x10`) but hash `0x24e1d9b4`, not `0x59a08847`. The graph set of the `execute` hook was full (200)
at +59 s, before the failure screen, so later graphs were not checked. Artifact 413 raised the cap to 2048.

Result (user: failure screen 5–10 s after the menu appears):
```
[+108335 ms] execute NEW graph #209: graph=0x10121bfc00 ret=0x59330d3 (Ghidra 0x65330d3) a2=0x102e98d230 a3=0x0 a4=0x102fdaa620 a5=0x10000240a0
  graph+0x38 = 0x1201868580  <== FAILURE HEADER via block (header at +0x10)
  graph+0x40 (bytecode size?) = 0x668
  block at +0x38: 20 fc 1b 12 10 00 00 00 20 fc 1b 12 10 00 00 00 47 88 a0 59 ff ff ff ff 08 00 00 00 ff ff ff ff 30 00 00 00 40 03 00 00 c9 05 00 00 d9 02 00 00
```
- The 40-byte `menu_session_failure_header` matches **at `graph+0x38 → block + 0x10`**, exactly the PC test (`is_menu_session_failure`).
  So the PC detector works unchanged on PS4 (graph wrapper `+0x38` = bytecode, header at `+0x10`). The first 16 bytes of the block are two
  pointers back to `graph + 0x20`.
- Seen once, only through `rs_menu_expression_execute`; **not** through `rs_menu_expression` (that hook saw 26 graphs, none matching).
- Caller: return address Ghidra `0x065330d3` in `FUN_06532f70` (one of the 9 instantiations listed above). Its decompile has
  `rs_menu_expression`'s body **inlined** on the context `ctx = *(state + 0x38)`, `state = *(param_2 + 0x30)`, when `*(int *)(state + 0x80) == 0`:
  ```c
  if (ctx[5] != 0) rs_menu_expression_reset(ctx);          // byte ctx+0x28
  r = (*(*ctx[2] + 0x10))();
  rs_menu_expression_execute(ctx[1], ctx[4], 0, *(state + 0x58), r);
  rs_menu_expression_publish(ctx[0], ctx[4], r);
  ctx[5] = 1;
  ```
  The PC hook on `menu_expression` therefore has no single PS4 equivalent: on PS4 the shared point is `rs_menu_expression_execute`
  (graph = first argument). Skipping `execute` there still runs `publish` in the caller (effect on a void `OnBegin` graph not checked).
- The menu lagged heavily during this run: the logging hooks write ~8 log lines per new graph on the game thread (graphs keep appearing in
  the menu, +75 to +108 s). Diagnostic cost only; a detection hook must log only on a match.

Confidence: failure graph detection **validé console** (header seen in memory through the `execute` hook, run 413). Hook point to replace the
screen: not decided. Replacing it needs the PS4 equivalents of `queue_menu_bam` / `local_level_request` (`Runtime/level_requests.cpp`,
`addr::runtime::local_level_request` = client vtable `+0x70`, `level_description_init/destroy`, `string_assign`): not found yet.

## Run 448b (artifact CI 448, `level_request=0`, all local-profile keys on) — user report (2026-10-11)

User report: the title screen with the background and "Démarrer" is back (no automatic load); after "Démarrer" the panel shows
"Configuration...", then the dialog "Impossible de rejoindre la session sélectionnée". Deduced: "Configuration..." is the
front-end's session-join step, the step ReSkate PC replaces with the BAM load (`menu_entry_hook`). Our startup request from the
client tick (runs 436–448) loads the level behind the front-end's back, which then stays on its own "Chargement..." panel.

## Port: `session_fail_bam=1` (2026-10-11, not tested)

Hook on `rs_menu_expression_execute` `0x064e60d0` (site `menu_execute`, same detour as `hook_exec`, 17 bytes displaced): while the
client is on the splash and no request was made, a graph whose `[graph+0x38]` block has the 40-byte failure header at `+0x10`
(hash `0x59a08847` tested first) is not executed; the next client tick (state 13 on the splash) enables the chunks and calls
`request_menu_bam` (Root + `lm_level`), with `level_request=0`. Difference with PC: ReSkate skips the whole `menu_expression`
(no publish); on PS4 the caller `FUN_06532f70` has it inlined, so `rs_menu_expression_publish` still runs after the skipped
execute (`à vérifier`, effect on a void OnBegin graph unknown).

## Run 449 (artifact CI 449, commit 01f5cab, `session_fail_bam=1`, `level_request=0`, `lm_level=bam`) — console log and user report

Read in the log: `session_fail_bam installed at …0x58e60d0 … displaced 17 bytes`; splash state 13 at +21344 ms; **+36803 ms
`session-join failure graph 0x10121bfd00 skipped, BAM requested from the tick`**; +37870 ms request Root + BAM; states 14, 5, 7, 8,
9 (+50869 ms), 13 at +63179 ms; login manager `Idle`; RimeLoadScreen as before (`reason 0x888264fd`); loadout 3 at +82929 ms;
last line +111328 ms. Expression graphs after state 13: same set as run 448 (486 vs 487, none new).

User report, in order: title screen with background, "Démarrer" pressed, the session-join error dialog still appears and goes away
by itself; then a "skate" screen on a black background with "Configuration..." (screen A); 5–10 s of world textures loading;
then a different screen, "skate accès anticipé" with a background and "Configuration..." (screen B), where it stays.

Deduced: the failure graph is detected and replaced by the BAM load through the front-end's own flow: the front-end now follows
the load (screen A, then screen B) instead of staying on "Chargement...". Open: (1) the dialog is still shown although the graph
was skipped at the same moment: it comes from another path (second header copy, native code, or the `publish` still run by the
inlined caller); (2) what screen B waits for.

## Run 450 (artifact CI 450, commit c5f55ec) — console log, video and photo

Read in the log: one pass of the failure graph only: `+36165 ms pass #1 graph 0x10121bf900 block 0x1201868580 header full,
splash 1, SKIPPED, from Ghidra 0x65330d3`; none afterwards (last line +135758 ms). Then Root + BAM: state 13 at +58747 ms, login
`Idle`, loadout 3 at +76560 ms, RimeLoadScreen unchanged.

Video (user, 79 s, frames every 4 s) and photo: black, white "skate." logo, title screen with background, "Configuration..." on it,
black "skate." with "Chargement..." (≈20 s), black, sky and mountains (BAM world seen by a camera), then a black "skate. ACCÈS
ANTICIPÉ" screen with "Configuration..." (photo, "© 2025 ELECTRONIC ARTS INC.", FPS 29.93), where it stays.

Deduced: the dialog is not produced by a second run of the failure graph. The final screen is a front-end screen shown over the
loaded level, configuring the character: see `global_offline_online_enabled.md`, `async_prepare=1`.

Run 454: `session_fail_bam` + `async_prepare` → the game leaves the front-end and the level closes its load screen
(`global_offline_online_enabled.md`, run 454). Detection on `rs_menu_expression_execute` and the BAM request from the tick:
**`validé console`**. The session-join error dialog still flashes before the load (not addressed yet).

## Update 1.29: the dialog comes from the publish still run after the skipped execute (2026-10-17)

**`validé console` (user report, 2026-10-21): the session-join dialog no longer appears.**

`rs_menu_expression` (IDA `0x5d27db0`, site `menu_expression`) is the PC `menu_expression`: optional reset, then
`rs_menu_expression_execute(a1[1] graph, a1[4], a4, a2, v)` and `rs_menu_expression_publish(a1[0], a1[4], v)`
(IDA `0x5d270a0`, offset `0x59270a0`, site `menu_publish`). All 13 callers of execute call publish right after it,
with the same second argument. ReSkate skips the whole `menu_expression`; the plugin skipped only execute, so the
failure graph's publish still ran: the probable source of the dialog that flashed in runs 449–454.
Plugin (`session_fail_bam=1`): when execute is skipped for the failure graph, its second argument is kept and the next
publish with that argument is skipped too (log `failure graph publish skipped`). Confidence `probable`.
