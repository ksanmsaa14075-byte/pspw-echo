# runtime: PlayGo and install chunk enabling (why `defaultinstallpackage` may stay off)

Context: `runtime_client_tick.md` (run 433). The sub-level superbundles (`bam_levelroot`, `isle_of_grom`, `sdm_int_*`) sit in
the install chunk `defaultinstallpackage` (id `5bdc6cd7c7c68958ea5642f1e578e2e2`, `alwaysInstalled = False`). The superbundle
lookup `FUN_0840b5f0` (`[0x0d47d008]->vtable[+0xd8]`) only sees enabled chunks. This note finds who enables a chunk on PS4.

No PC counterpart: ReSkate (PC, Steam) has no PlayGo; there is no `addr::` entry. Found on 2026-10-10, static only
(Ghidra MCP). Nothing here is tested on the console.

## PlayGo manager object — Ghidra `0x0d47b238` — confidence `probable`

Static object built by `FUN_08400140` (static init): `_DAT_0d47b238 = &DAT_0c89b788` (primary vtable), `__cxa_atexit(FUN_083d0590,
0x0d47b238)`. Vtable slots from `get_xrefs_to` (DATA refs inside the vtable): `0x0c89b7c8` (+0x40) = `FUN_083d1560`,
`0x0c89b7e0` (+0x58) = `FUN_083d08d0`. `FUN_083d08d0` calls `(*param_1 + 0x40)` and `FUN_083d0c50` does too: consistent.

Fields (from the three functions below, offsets from the object):

| Offset | Meaning |
|---|---|
| `+0x08`..`+0x10` | vector of chunk entries, stride `0xc0` |
| `+0x1d0` | PlayGo init buffer (`0x200000` bytes, size at `+0x1d8`) |
| `+0x1e0` | PlayGo handle (`scePlayGoOpen`) |
| `+0x1e4` | u16 PlayGo chunk ids queried (count at `+0x504`) |
| `+0x2ac` | `scePlayGoGetToDoList` output (100 entries max) |
| `+0x43c` | u8 locus per queried chunk (0 not downloaded, 2 local slow, 3 local fast) |
| `+0x4a0` | u8 group per queried chunk (entry `+0x48`) |
| `+0x508`, `+0x50c` | per-group counters |
| `+0x510` | `scePlayGo` polling thread object |
| `+0x518` | u8: every chunk locus 2 and none missing |
| `+0x519` | u8: PlayGo opened |

Chunk entry (stride `0xc0`): `+0x00` u16 PlayGo chunk id, `+0x18` name (16-byte SSO string: byte `+0x27` bit 7 = heap, then
pointer `+0x18`, length `+0x20`; else inline, length `0xf - byte +0x27`), `+0x30` u64 passed along, `+0x38` u32 type
(`0x19` = name used as is), `+0x3c` u8 skip in enable pass, `+0x3d` u8 not a PlayGo chunk, `+0x41` u8 queried, `+0x48` u8 group.

## rs_playgo_init — `0x083d08d0` (vtable +0x58) — confidence `probable`

`sceSysmoduleLoadModule(0x83)`, `scePlayGoInitialize`, `scePlayGoOpen`. On any failure: `this->vtable[+0x40]()` at once
(enable pass, with `+0x519 = 0`). Else collects entries with `+0x41 != 0 && +0x3d == 0`, `scePlayGoGetLocus` into `+0x43c`;
if all are locus 2 and `[0x0d115260] == 2`: enable pass at once. Else sets the language mask and calls `rs_playgo_poll(this, 1)`:
if the PlayGo to-do list is empty the enable pass runs at once, otherwise it starts the `scePlayGo` thread `FUN_083d0fd0`.

## rs_playgo_poll — `0x083d0cc0` — confidence `probable`

Updates locus/progress per chunk (`FUN_083d1180`), then `scePlayGoGetToDoList(handle, +0x2ac, 100, &n)`. Returns 1 (keep
polling) if the call succeeds with `n != 0`; otherwise runs the enable pass (`vtable[+0x40]`) and returns 0.
`FUN_083d0fd0` (thread): `do { sleep 300.0 s; } while (rs_playgo_poll(this, 0));` — so with a non-empty to-do list the enable
pass is delayed by 300 s steps, and never runs while the list stays non-empty.

## rs_playgo_enable_local_chunks — `0x083d1560` (vtable +0x40) — confidence `probable`

- `+0x519 == 0` (no PlayGo): `[0x0d47d008]->vtable[+0x120]([0x0d47d008], 5)` = `rs_superbundle_enable_chunks_by_filter`.
- Else, for each entry with `+0x3d == 0 && +0x3c == 0`: `scePlayGoGetLocus(handle, &id, 1, &locus)`; if it succeeds and
  `locus == 3 || (locus == 2 && [0x0d115260] != 0)`: `[0x0d47d008]->vtable[+0x128](mgr, name, type, "…")` (name truncated at
  its last `_` unless type `0x19`).

`[0x0d115260]`: only read (3 xrefs, no write in code): probably a setting bound by reflection.

## Superbundle manager `[0x0d47d008]` (vtable `0x0c89be08`) — confidence `probable`

Slots read with `get_xrefs_from` on the vtable: `0x0c89bee0` (+0xd8) = `FUN_0840b5f0` (lookup, known), `0x0c89bf28` (+0x120) =
`FUN_0841f790`, `0x0c89bf30` (+0x128) = `FUN_0841fd30`.

- `rs_superbundle_enable_chunk` `0x0841fd30`: under the mutex `+0x120`, for each `*it` in `[+0x148, +0x150)`:
  holder = `[[*it + 0x58] + 0x28]`, `rs_install_chunk_find(holder, name, type, suffix)`; first hit: if byte `+0x168 == 0`, set it
  to 1 and call `FUN_0841e000(mgr)` (rescan).
- `rs_install_chunk_find` `0x083d41d0`: walks `[holder+0x28, holder+0x30)` (chunk pointers): match `u32 +0x118 == type` and
  case-insensitive name `+0x100` (SSO string, flag byte `+0x10f`).
- `rs_superbundle_enable_chunks_by_filter` `0x0841f790`: for every chunk of every holder, decides with a jump table on the
  filter (`< 8`) or `[0x0d4a4fe0]`, also gated by `[0x0d47b828]->vtable[+0x20](id +0xd8, +0xe0)`, then sets `+0x168 = 1`.

Install chunk object: `+0xd8` 16-byte id, `+0xe8` string, `+0x100` name, `+0x118` u32 type, `+0x124..+0x129` flags,
`+0x168` u8 enabled.

## Hypotheses for the console (to check with the read-only probe `probe_playgo`)

1. PlayGo opened, to-do list not empty (language chunks, or the fake install), so the enable pass never ran: only chunks
   enabled by another path (initial package) are on.
2. Enable pass ran but the PlayGo locus of the `defaultinstallpackage` chunk id is not 3 (and not 2 with `[0x0d115260] != 0`).
3. The entry has `+0x3c` or `+0x3d` set, or no PlayGo entry maps to it.

The probe logs, once after the watcher starts: the PlayGo object fields, every chunk entry (id, name, type, flags, locus) and
every install chunk of the superbundle manager (id, name, type, `+0x168`).

## Run 434 (artifact CI 434, commit 1bfd9b6, Isle_Of_Grom) — console log

Read in the log (`probe_playgo` at +60008 ms):
- PlayGo opened (`+0x519 = 1`), 5 chunks queried: ids `0x23, 0x25, 0x26, 0x27, 0x28`, **locus 0 for all five**;
  `+0x518 = 0`, polling thread `+0x510 = 0`.
- Entries: every named `initialinstallpackage*` entry and the unnamed ones have `+0x3c = 1`. The four `defaultinstallpackage`
  entries (`0x25` `_en` type 0, `0x26` type `0x19`, `0x27` `_de` type 2, `0x28` `_fr` type 1) have `+0x3c = 0`.
- Superbundle manager `vtable 0x0c89be08` (matches). Install chunks: all `initialinstallpackage*` enabled (`+0x168 = 1`);
  `defaultinstallpackage` (`5bdc6cd7c7c68958ea5642f1e578e2e2`, type `0x19`) and `_de`, `_en`, `_fr` **`+0x168 = 0`**.
- Still blocked at state 9 (client ghost `+0x7c80 = 1`).

Deduced:
- No polling thread: `rs_playgo_poll(this, 1)` returned 0, so the enable pass ran once at init and skipped the
  `defaultinstallpackage` entries because their locus is not 3. Hypothesis 2 above.
- Locus 0 even for `0x23` (`initialinstallpackage`, which is enabled anyway, `+0x3c = 1` before the pass): PlayGo on this
  install does not report these chunk ids as local (ids unknown to the package `playgo-chunk.dat`, or the call failed and left
  the array at 0). Not checked: the return value of `scePlayGoGetLocus` is not logged.
- `+0x3c` behaves as "already enabled" (set on the entries enabled at boot).

## Fix under test: `enable_chunks=1` (redo the enable pass without the locus test)

Addresses added to `src/build/ps4-1.25/addr.h` (confidence `probable`, not tested):
- site `superbundle_enable_chunk` `0x0841fd30`, 32 bytes `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 18 4c 8b bf 30 01 00 00
  41 89 d4 49 89 f5 48 8d` (read from `input/eboot.bin` at file offset Ghidra − 0x1000000 + 0x4000).
- `ADDR_SUPERBUNDLE_VTABLE` `0x0c89be08` (run 434 log: manager vtable Ghidra `0xc89be08`), slot `+0x128` = `0x0841fd30`
  (`get_xrefs_from 0x0c89bf30`).
- `ADDR_CHUNK_NAME_SUFFIX` `0x0b05b8b6`: the 4th argument of both calls in `0x083d1560` (`lea rcx,[0xb05b8b6]` at
  `0x083d15e2` and `0x083d17b6`); the byte there is `00` (empty string, followed by `language`).

Call, as the game does it (disassembly of `0x083d1560`): `rdi` = `[0x0d47d008]`, `rsi` = entry name, unchanged for type `0x19`,
else cut before its last `_` (`0x083d1670..0x083d178e`); `edx` = entry type `+0x38`; `rcx` = suffix. Only entries with
`+0x3c == 0 && +0x3d == 0`. Done once from the client tick, on the splash at state 13/21 before our level request, which
waits 1 s more. The plugin checks the manager vtable, the slot, the 32 bytes and the suffix byte first; on mismatch nothing
is called. `probe_playgo` runs right after to log `+0x168`.

## Run 435 (artifact CI 435, commit 67ef1cb, `enable_chunks=1`, Isle_Of_Grom) — console log and photo

Read in the log (the file also still held run 434 above it: it was not reset at this launch):
- +20468..20487 ms (splash, state 13): 4 calls `vtable[+0x128]` for entries 23..26 (`defaultinstallpackage` type 0, `0x19`, 2, 1).
- Right after: install chunks `defaultinstallpackage`, `_de`, `_en`, `_fr` all `+0x168 = 1`.
- +21501 ms: our level request Root + Isle_Of_Grom. State 9 at +38642 ms; the sub-level ghost (entity `0x7f1d1a5f`) still has
  `+0x7e = 0xfa` at +53117 ms, then **state 10 at +53694, 12 at +53850, 13 at +54350** (Root + Isle_Of_Grom).
- First time a sub-level request leaves state 9.

Photo (user, after the log): skate. logo screen with a loading panel "Configuration..." (new; earlier runs at state 13
showed "Chargement").

Deduced: the defaultinstallpackage chunk was the state 9 blocker; the sub-level bundle loaded in ~15 s once the chunk was
enabled. Confidence of the four addresses of this note: `validé console` for the enable path (vtable, slot `+0x128`,
`0x0841fd30`, suffix) — they were called and had the expected effect.

## Installed `sce_sys` and the "all local" flag (2026-10-11)

Read in `game/` (read only): `Update/Image0/sce_sys` is the 1.23 one (user: the 1.25 `sce_sys` could not be dumped), identical
to `Base/Image0/sce_sys` for `param.sfo` (`VERSION 01.23`, `APP_VER 01.00`, `SYSTEM_VER 4.70`), `playgo-chunk.dat`,
`playgo-manifest.xml` (`chunk_count="1"`, one scenario, chunk 0), `npbind.dat`, `nptitle.dat`. The game's own PlayGo ids
(`0x1b..0x28`) are not in it: run 446 probe, 5 queried chunks (`0x23`, `0x25..0x28`) all locus 0, `+0x518 = 0`,
`+0x508 = 5`. This is the origin of the locus 0 handled by `enable_chunks`.

Who reads `+0x518`: `rs_playgo_init`/`rs_playgo_poll` (writes `0x083d0b1f`, `0x083d0b52`, read `0x083d0d79`) and the accessor
`0x083f9c90` (`movzx eax,[rdi+0x518]; ret`) = vtable `0x0c89b788` slot `+0x28` (`0x0c89b7b0`, only DATA ref). Neighbour slots:
`+0x20` = `0x083f9c80` (`return 1`), `+0x30` = `0x083f9ca0` (`return 0`), `+0x38` = `FUN_083f9cb0`. The manager is published at
`[0x0d47b828]` (`0x08c9394e`); of its 32 loads, the calls through it within 14 instructions use `+0x20` (3), `+0x30` (1),
`+0x38` (3), `+0x40` (1), **never `+0x28`**. Deduced: no direct consumer of the "all local" flag found; the incomplete
install seen by PlayGo is not shown to be what keeps the panel (`probable`, a call through a copied pointer is not excluded).
