# mods — when the engine reads superbundle TOCs and cas paths (live merge)

What the live merge (`src/modmerge/run.cpp` `run_live`, ReSkate `live_mods.cpp`) relies on. Read in IDA, base
`tools/ida/eboot_129.i64` (offset = IDA − `0x400000`). Nothing renamed, nothing added to `src/build/`: the live merge
only writes files, it hooks and patches nothing.

Confidence: **probable** for what each function does (read in the decompiled code), **à vérifier** for what the
live merge deduces from it (below). Nothing here is validé console.

## Functions (first 32 bytes)

| IDA | offset | role | bytes |
|-----|--------|------|-------|
| `0x7CB8A60` | `0x78B8A60` | layout manager vtable `0xC0CB1F8` slot +0x1c0: mounts a superbundle's TOC | `554889e54157415641554154534881ec28020000488b05b5cf580448898d20fe` |
| `0x7C8A8D0` | `0x788A8D0` | per layer: does the `.toc` exist | `554889e54157415641554154534881eca8000000488b0545b15b044889fb4c8d` |
| `0x7C8A600` | `0x788A600` | per layer: reads the `.toc` (VFS open `sub_8DC47A0` flags `0x2000001`, envelope `sub_7C8A740`) | `554889e54157415641554154534881eca80000004c8b2d15b45b044989cf488d` |
| `0x7CB83A0` | `0x78B83A0` | slot +0x98, calls +0x1c0 | `554889e54157415641554154534881ec88000000488b0575d65804894d8c4989` |
| `0x7CCC060` | `0x78CC060` | runs the pending mounts (lock at `a1+36`), calls +0x1c0 | `554889e54157415641554154534883ec484c8bbf300100004989fe4c8da72001` |
| `0x7CB8820` | `0x78B8820` | registers cas paths per install chunk (map at `a1+256`, `sub_7CC6600`) | `554889e54157415641554154534881eca8010000488b05f5d158044889b540fe` |

Path vtables: `0xC0CAF10` (`.toc`), `0xC0CAF48` (`.sb`), `0xC0CAFA8` (cas; `sub_7C8B500` formats `<dir>/cas_%02d.cas`).

## Read in IDA

- `sub_7CB8A60` walks the layers, tests the `.toc` (`sub_7C8A8D0`) then reads it (`sub_7C8A600`), and keeps 40-byte
  entries per superbundle. This is the only TOC read found: a TOC is read when its superbundle is mounted.
- `sub_7CCC060` is reached from slots +0x40/+0x48/+0xc8/+0xd0/+0x118/+0x120/+0x128/+0x130 (mount / unmount requests).
- The cas map key is `chunk<<48 | superbundle<<16 | archive` (`sub_7CB8820`), built from the mounted `layout.toc`.

## Deduced, à vérifier on console

- A superbundle mounted after the live merge (the next level) reads the new TOC. Whether reloading the **same** level
  unmounts and remounts its superbundles was not proven.
- New data is appended to existing `cas_NN.cas` files: works only if the engine opens archives lazily or does not
  cache their size. Not proven.
- A new `(chunk, archive)` not in the mounted `layout.toc` cannot be registered live: `run_live` throws `NeedsRestart`
  and the next boot merges (stamp removed).
- A TOC no mod changes any more is replaced by the game's own `/app0/Data/<rel>` bytes inside the patch folder;
  assumed valid there (same bytes the Data layer reads).
