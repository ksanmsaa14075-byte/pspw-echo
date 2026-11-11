# Physics tuning asset and the per-skater block (1.29) — confidence `probable`, not ported

ReSkate: `Extension/Skater/physics_tuning*.cpp`, `Build/20260929/physics_tuning.h` (PC: asset global RVA `0x7785dc0`, `refresh_block` `0x4750f30`).
IDA `eboot_129.i64`, 2026-10-21. Module offset = IDA - `0x400000`.

| item | IDA | module offset | proof |
|---|---|---|---|
| `refresh_block(block)` | `0x86d3240` (2955 bytes) | `0x82d3240` | stores `[rdi+0x7d0..0x7dc]` first like the PC function; then copies ~60 asset fields `[r14+0x3770..0x4560]` into `[rdi+...]`, curves through `sub_77C9B40` |
| asset global `engine tuning` | `qword_CDF3198` | `0xc9f3198` | `r14 = qword_CDF3198` is the asset the function reads (PC asset size `0x4580`: the largest offset read is `0x4560`) |
| first 16 bytes of `refresh_block` | | | `55 48 89 e5 41 56 53 c5 fa 10 05 61 4e 72 04 48` (RIP-relative at byte 8: not hookable by the SDK detour; it is only called) |

The block is `core+0x418` (`0xc98` bytes), `core` = the skater component's physics core (the one No Bail and noclip find, `skater_noclip.md`).
Writing asset floats then calling `refresh_block(core+0x418)` applies a change to the live skater.

## Why it is not ported yet
ReSkate names every field from the game's EBX data (`Jump.MaxHeight`, ...). The plugin has no EBX reader, so sliders on raw
offsets would be meaningless. Options: (a) port a short list of fields whose names are known from the PC trainer and check each
offset against the PC `physics_tuning.h` groups (Footplant `0x20`, Trucks `0x2a0`, Jump `0x2e10`, Mode `0x435c`, Deck `0x43d8`, Wheels `0x452c`);
(b) read the field names from the in-memory TypeInfo (hash to name). Not started.

## 2026-11-01: the asset layout is PC's, the field names are not on the console

**Layout = PC (`probable`).** PC `refresh_block` (`Skate.exe` `0x144750f30`) reads the asset through one-line accessors
(`mov rax,[0x147785dc0]; add rax,<group>; ret`, at `0x1447635d0..0x144763760`: groups `0x2a0`, `0x310`, `0x15b8`, `0x2ad8`,
`0x3590`, `0x37b0`, `0x3bb8`, `0x4050`, `0x4230`, `0x43d8`, `0x4560`, `0x4570`). Resolving them gives 49 scalar asset offsets;
34 of them are read at the very same asset offset by the console `refresh_block` (`[r14+X]`), into the same block offsets
(e.g. block `+0x10` <- asset `0x4560`, `+0x20` <- `0x37a0` (PC `0x3590+0x210`), `+0x24` <- `0x377c` (PC `0x3590+0x1ec`)).
The other 15 PC reads go through another register (not parsed), the console-only reads are the inlined curve copies.
The asset size bound (`0x4560` + 0x20) matches PC `asset_size` `0x4580` too. So a PC offset of this asset is very likely the
console offset: still to check field by field before writing one.

**No field names in the eboot (checked).** No string `JumpMaxHeight`, `NaturalAirMaxDist`, `WipeoutMaxLandingSpeedDown`,
`SkatePhysicsTuningAsset`, `DataContainer`, `GameObjectData` in any segment (only enum value names and script parameter
names exist, e.g. `PhysicsMode_None`). No 32-bit hash of those names either (djb2 xor/add, FNV-1, FNV-1a, seeds 5381 and
0x811c9dc5, plain and lower case: only random code hits). PC `Skate.exe` has none of these strings either: ReSkate reads the
names from the game data (`physics_tuning_model.cpp`, EBX `Gameplay/SkatePhysicsTuning` in `bam_levelroot`).

IDA: `rs_physics_tuning_refresh_block` (`0x86d3240`), `rs_physics_tuning_asset` (`0xCDF3198`), renamed 2026-11-01.

## What is left for SANDBOX > TUNE "Presets and dials"
The dials, presets and the Skate 3 preset (`trainer_skate3.inc`) are all keyed by name (`physicsmode.jumpmaxheight`).
The name -> offset table must come from EBX data: either the PC game's `Data/` (same layout as shown above; reading it
needs the user's permission, it is outside the repo) or the PS4 game's data (not in `game/`). A small offline generator
(EBX type descriptors of `SkatePhysicsTuningAsset`, as `physics_tuning_model.cpp::walk`) would emit a static
`{name, offset, kind}` table into `src/build/ps4-1.29/`. Until then the menu row stays NOT YET.
The data-defined classes of `trainer_classes.inc` (names, defaults, class offsets) are found by a memory scan on PC: not
ported (a background scan of the game's writable memory, nothing to verify without the console).

## 2026-11-11: how ReSkate gets the names, and the routes left (trainer audit; IDA was not reachable this session)
**ReSkate's route (read in `Extension/Skater/physics_tuning_model.cpp`, `Engine/Resource/ebx_document.cpp`).** Offline, at startup, from the
installed PC game's `Data/`: bundle `win32/levels/game/bam_levelroot/bam_levelroot`, EBX `Gameplay/SkatePhysicsTuning`
(`SkatePhysicsTuningAsset`). The EBX file's RFL2 reflection chunk carries a `hash -> string` name table, and `walk()` pairs each
field's `dataOffset` (an offset in the in-memory asset) with its name. The names live only in the data file; the running
game (PC and PS4) has the 32-bit hashes at most. `Extension/Trainer/Test/tuning_dump.cpp` prints exactly the table we need
(`name <tab> offset <tab> kind <tab> default`).
Neither `trainer_skate3.inc` nor `trainer_presets.cpp` has an offset: they are keyed by name (`physicsmode.jumpmaxheight`).

**Routes for the console, none usable today:**
1. *Generate `{name, offset, kind, default}` on the PC from the PC game's `Data/`* with ReSkate's own `read_game_tuning` (the Engine
   code behind `pc/modmerge` builds on Linux). Needs your OK to read the game's `Data/` outside the repo (CLAUDE.md rule), then a
   `src/build/ps4-1.29/tuning_table.h`. The PC offsets are only `probable` for the console (34 of 49 accessor offsets matched
   above, PC is 0.32.2 and the console 1.29): the plugin must compare a few defaults of the table against the live asset
   (`rs_physics_tuning_asset`) before enabling a dial, and refuse the whole table on a mismatch.
2. *Read the console's own EBX at run time* (TOC + CAS + Oodle + RFL2 parser inside the plugin): heavy, nothing verifiable here.
3. *Match runtime TypeInfo field hashes* (the asset's `+8` type info): needs IDA to read the console's FieldInfo layout and to prove the
   hash function against one known field. Not done (earlier hash searches only tried 5381 xor/add and FNV on whole names).
Until route 1 is chosen, SANDBOX > TUNE > "Presets and dials" stays NOT YET.
