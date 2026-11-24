# Custom map terrain: crash in the terrain entity create function

Map studied: `brassy-bedroom` (`levels/game/dingolevel_reskate_bedroom2`). After the merge it loaded, then crashed
(2026-11-24): SIGSEGV, fault address `0x31c`, rip `e+0x5e805de` (IDA `0x62805de`).

No address here goes into `src/build/`: the fix is in the merge (`src/modmerge/vfs/merge.cpp`).

## Functions (IDA 1.29, renamed)

| IDA | Offset | Name | First 16 bytes |
|---|---|---|---|
| `0x6280530` | `0x5e80530` | `rs_terrain_entity_create` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` |
| `0x89F5850` | `0x85f5850` | `rs_terrain_manager_acquire` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` |

## Evidence chain (read in IDA)

- `qword_CE1FA48` is the terrain manager. The functions that use it reference the strings `"Terrain"`,
  `"TerrainStreamingTree"` and `"TerrainStreamingTreeNode"`.
- `rs_terrain_manager_acquire` gets or creates the manager's terrain object (vtable `0xC157438`, ctor `sub_89F5FF0`).
- `rs_terrain_entity_create` calls its vfunc `+0x40` (`sub_89F21C0`), which calls `+0x30` (`0x89F2E70`). That reads
  `asset+0x20 & ~4`, then `+0x30`. If the value has bit 0 set (an unresolved EBX import), it returns 0.
- Back in `rs_terrain_entity_create`, the game reads `[0 + 0x31C]` from that null result: this is the crash.
- The sampling callbacks set up there (`sub_627B890`, `sub_62794E0`) read a height and material grid.

## Evidence (read in the merge log, 2026-11-24)

- Bedroom TOC: "the PS4 game has 57659 of the 59688 EBX, 30150 of the 30225 resources". 2304 "not on PS4" lines.
- Among them: `not on PS4: EBX levels/game/bam_levelroot/citymapassetterrain/terrain.streamingtree_win32`, and the
  resource of the same name (type `22FE8AC8`). Also `terrain.layergraph_win32`.
- Mirage, Nuke, Bo2_Grind and Skate3Improved show the same terrain lines.

## Evidence (PS4 game TOC, `bam_levelroot.toc` dump)

- The PS4 game has the same files with `gen4b` in place of the last `win32`. Examples:
  `terrain.streamingtree_gen4b` (resource type `22FE8AC8`, 49499 bytes), `terrain.layergraph_gen4b`,
  metricsassets, meshvariationdb, networkregistry, shaderstate, and the ui flipbook textures.
- Of the bedroom bundle's 153 `_win32` names, 150 exist on PS4 as `_gen4b`. The 3 that do not are
  `..._win32_shaderstate/shaderblockdepot_<hash>`.

## Cause

Deduced: the merge copied the PS4 `terrain` EBX of `citymapassetterrain`, but it dropped `terrain.streamingtree_win32`.
That name does not exist on PS4. The streaming tree the PS4 terrain imports (`_gen4b`) was then missing from the
custom map's superbundle. The import stayed unresolved, and the terrain create function read through a null pointer.

Not checked: whether the PS4 `terrain` EBX imports the `_gen4b` streaming tree by its guid.

## Fix

In the new-superbundle path of the merge, a game file that a bundle lists is looked up first under its own name. If
that fails, the merge tries its PS4 platform name (`gen4b_name`: the last `win32` becomes `gen4b`). On a hit, the merge
copies the PS4 file under its PS4 name. `kStampVersion` is `merge 2026-11-24.4`.

Confidence: **probable** (the IDA chain is read; the missing asset is deduced from the log and the TOC).

## To fetch next time the game runs

- `orbiskate.log` after the re-merge: there should be about 150 fewer `not on PS4: ... win32` lines per custom map.
- The crash log or `orbiskate.log` after loading bedroom, and Mirage.
- The PS4 `citymapassetterrain/terrain` EBX, to confirm that it imports `terrain.streamingtree_gen4b`.
