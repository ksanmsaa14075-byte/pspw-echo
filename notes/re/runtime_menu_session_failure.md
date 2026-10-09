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
