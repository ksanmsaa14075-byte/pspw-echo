# Custom map: nothing drawn, skater untextured (shader states and shader block depots)

## Symptom (bedroom, log `t9`, 2026-11-25, stamp `.7`)

No crash any more (`1931 PS4 ANT definitions added in place of 1928 PC ones`). User screenshots: the skater floats or
stands on one flat grey square, no map geometry, blue sky/fog colour all around, height HUD 0.0 ft. The user's custom
skin (cosmetic mod, fine in the game's maps) draws flat salmon, untextured, only in this map. `rc2_null_guard` fires
from entry 49 of 59 on, only after the bedroom's level request (log line 13497, then 14276+).

## Shader block depot (resource type `0x73312045`)

Same layout on PC and PS4 (host tool, decoded payloads):
- u64 at 0 = `0x10`, then a table at `0x10` of `{u64 key, u64 offset}`;
- each block starts `0c000000 <hash8> 30fcc514 0100 …`;
- resource meta = `{reloc offset, reloc size, 0x01190003, count}`.

Its keys are entries of the matching shader state DB (`<root>_<plat>_shaderstate_db`, type `0xE2E6955B`), and the
keys do not depend on the platform:

| depot | keys | in the PC DB | in the PS4 DB |
|---|---|---|---|
| PS4 `bam_levelroot_gen4b_shaderstate/shaderblockdepot_2935358401590985547` (85140 bytes) | 448 | 406 | 406 |
| bedroom's own depot (mod data) | 237 | 237 (mod's PC `dingolevel_root_win32_shaderstate_db`) | **0** |

The depot's name ends with a number that is not in its data and differs between PC and PS4 for the same depot:
`bam_levelroot_win32_shaderstate/shaderblockdepot_6748045137296043854` (PC 0.32.2) and
`bam_levelroot_gen4b_shaderstate/shaderblockdepot_2935358401590985547` (PS4 1.29, rid `270bbbfcfbd779c5`). The PS4
level root lists 1271 depots, 1266 named `…_gen4b_shaderstate/shaderblockdepot_<n>`, no two with the same part before
`<n>`.

## (a) Map geometry: the map's own shader states are PC only

The bedroom ships a modified PC `dingolevel_root_win32_shaderstate_db` (4168632 bytes decoded, `0xe23` entries; PS4's
`dingolevel_root_gen4b_shaderstate_db` has 2422912 bytes, `0x880` entries). The merge leaves it out (PC data the PS4
game cannot read). Its own depot's 237 keys are all in that PC DB and none in the PS4 one: the map's render meshes
name shader states the PS4 game does not have, so nothing of the map draws. Physics is taken as it is
(`mods_custom_map_load.md`), so the skater stands on the floor (0.0 ft).

Confidence: **sûr** at the data level (host tools), not tested in IDA. The remap below is the fix tried.

### Shader state DB and lookup table formats (lu, host tools on decoded copies)

- DB `<root>_<plat>_shaderstate_db` (`0xE2E6955B`): `[payload][relocations][tail]`. Resource meta =
  `{u32 payload size, u32 relocation size, u32 tail size, 0}`. The payload starts with `u32` item count (PC `0xe23` = 3619,
  PS4 `0x880` = 2176). Tail = `u32` state count, then states sorted by key: `{u64 key, u32 n, u32 item[n]}`, up to
  the end of the file.
  - PS4 `dingolevel_root_gen4b_shaderstate_db`: 2422912 bytes, meta `0x122d20 0x17a5c 0x115104`, 57902 states.
  - PC (the 5 maps): meta `0x242810 0x27260 <tail>`, heads byte-identical between maps, so their item indices are the same.
    Only the tail differs (bedroom 58200 states).
  - The PS4 head holds the state count only at the start of the tail (no other `57902` u32 in the file).
- Lookup table `<root>_<plat>_shaderstate_streamabletexturesetlookuptable` (`0x2D254A89`): `{u64 key, u64 value}`
  sorted by key, no header, meta zero. PS4: 926432 bytes = 57902 records. The keys are exactly the DB keys.

### Remap (lu, host check `make modmerge-shader-state-test`, 2026-11-26)

On the 57902 states both platforms have:
- each PC item list always stands for one PS4 item list (1996 distinct, none ambiguous; arities (4→2) 31658,
  (5→2) 18326, (2→1) 3742, (1→1) 2852);
- each PC lookup value stands for one PS4 value (172 distinct, 117 the same number).

A map's own states are then the PS4 list and value of their PC list and value. Per map, merged in this order:

| mod | states the PS4 DB lacks | added | already added by an earlier map | left out (PC item list never seen on a shared state) |
|---|---|---|---|---|
| brassy-bedroom | 298 | 217 | 0 | 81 (21 lists) |
| anton-CS2_Mirage | 474 | 413 | 9 | 52 (20 lists) |
| anton-CS2_Nuke | 688 | 627 | 9 | 52 (20 lists) |
| relsmodding-Bo2_Grind | 1025 | 964 | 9 | 52 (20 lists) |
| 333-Skate_3_Improved | 5760 | 5699 | 9 | 52 (20 lists) |

No lookup value was left untranslated. Total: 7920 states added. The 9 states the later maps share with the bedroom
were translated the same way.
- The 52 left out in every map have the same 20 lists, so they are PC-only game states, not map ones.
- The bedroom loses 29 more, all with the single PC item list `[1138]`: item 1138 is in no state the PS4 DB has.

Déduit: everything in the maps that uses item 1138 still draws nothing on the bedroom. The other maps lose none of
their own states.

Stock round trip (lu): the PS4 DB and lookup read and written back without new states are byte-identical.

Fix (stamp `merge 2026-11-24.10`, `resource/shader_state.cpp`): in the PS4 `dingolevel_root` bundle, the DB and lookup
table become the PS4 ones plus the states the maps add. The head (payload and relocations) is the PS4 one unchanged,
and only the tail and the meta tail size change. The mods' PC copies are no longer left out; they are read for the
remap. Log per mod: `shader states: N the PS4 game lacks, A added, …, left out L`, then the left-out lists.

Déduit, not tested: the PS4 items behind a translated state are the game's own shader items, so their compiled
shaders exist. Whether the map then draws depends on its depot blocks, which are taken as is: the 448 keys of the
PS4 `bam_levelroot` depot have the same hash and size on PC and PS4. **à vérifier** on the console.

## (b) Skater untextured: the game's PC depots, none on PS4

The character compositing assets (`gameplay/characters/data/compositing/face_texturecompositorasset`,
`cas_rsp_facecompositing`, `.layergraphs_shaderblockdepot`) are in the PS4 level root's main bundle
(`gen4b/levels/game/bam_levelroot/bam_levelroot`), which in the bedroom is its PC copy
`win32/levels/game/dingolevel_reskate_bedroom2/dingolevel_reskate_bedroom2`. That bundle lists the game's PC depots
`bam_levelroot_win32_shaderstate/shaderblockdepot_6748045137296043854`, `bam_coregameassets_…_12937733901070835605`
and `citysystems_…_16892538413956499524`: not on PS4 by name, left out (`t9`: `not on PS4: resource …`). The PS4
`bam_levelroot_gen4b_shaderstateshaderstateassetid` (rid `080af155e882788b`, 32 bytes), found under its PS4 name
(`gen4b_name`), is taken, but the PS4 depot it goes with is not. Deduced: the skater's (and the skin's) materials have
no shader blocks, hence the untextured look and probably the NULL bindless descriptors. Confidence: **probable**.

Fix (stamp `merge 2026-11-24.8`): the game index (format 4) records each PS4 depot's name; a map bundle that lists a
game PC depot the PS4 game has not gets the PS4 depot whose name, up to `shaderblockdepot_`, is the PC one's PS4 name
(`merge.cpp`, `depot_prefix`). The 13 distinct PC depots the 5 maps of `t9` lose all have a PS4 depot under that name
(host check against the PS4 level root list).

Result (lu, user screenshots, stamp `.9`): the skin is still wrong in the bedroom and Mirage, and the skater is pure
black in Nuke. So (b) alone does not fix it. Déduit: probably the same missing states as (a), or missing lighting
data. To check with `.10`.

## (c) Custom skin untextured in a custom map: the mod's SkaterLoader stays in the game's levels

Lu (log `t17`, stamp `.10`, 2026-11-26): the stock skater is textured in the bedroom, but the Genetics-SmokeyBundle skin
is not, while it is fine in the stock maps. The mod changes one resource in each of the game's level TOCs
(`bam_levelroot`, `dingolevel_ftue_island`, `isle_of_grom`, `mpr`, `sdm_int_001/002`). Host listing of its
`bam_levelroot.toc`: the only file it stores is `characters/lua/skaterlualoaderasset`, a Lua script (type `EC383B87`,
rid `b2060a740ecdbb95`, 32220 bytes decoded, `Source/Characters/Lua/SkaterLoader.lua`). The bedroom's main bundle
lists the same script, same rid, as a game file (PC cas 45), so the merge gave it the PS4 game's stock copy.

ReSkate PC does the same carry-over (`mod_merge_overrides.cpp`: "Maps carry stock SkaterLoader too. Replacing it only in
the game's bundles loses custom cosmetic material targets on a map transition"; `mod_merge_combine.cpp`, `replace` on
`overrides.scripts`).

Fix (stamp `merge 2026-11-26.11`): the merge keeps the highest-priority mod's version of each game Lua script a mod
stores in a game superbundle (`scripts`). A custom map's bundle that lists that script as a game file, with the same
rid, gets the mod's version (log line `script … from <mod>`). Déduit: the costume parts then find their material
targets in the map. **à vérifier** on the console.

Game EBX the mods change (ReSkate's `overrides.changed`, which also goes to the maps). Lu (`t17`): SmokeyBundle changes
no EBX of a level TOC; other mods do (Skate3_HUD 16 per level, mxtpasontop-soeuretwastingshit 279, the map mods' own
`bam_levelroot` EBX). Up to stamp `.11`, a custom map kept the PS4 game's copy of those.

Fix (stamp `merge 2026-11-26.12`, `merge.cpp`, `game_edits` / `carry_ebx`): the merge records, per game EBX, each
asset mod's first copy in priority order. Map mods (`reskate-levels.json`) are left out, as ReSkate leaves out
`provides_levels` mods; their Lua scripts are no longer carried either. A map bundle that lists that EBX as a game file
gets the mods' copies merged into the PS4 one, made once for all maps (log `… the mods' copy goes to the custom maps`,
then a count line `custom maps: N of their bundles' game EBX are the mods' copies`). Its imports must be ones the PS4
copy already has: what the mods add to the game's bundles is not loaded with a map. **à vérifier** on the console.

Shader states of skin mods: BindyCot-Homer_Simpson adds its 17 states to
`delmargameconfiguration_gen4b_shaderstate_db`, in `globals.toc`. Déduit: that superbundle stays loaded in every level,
custom ones included, so those states need no copy in `dingolevel_root`'s DB. Not checked in IDA.

## (d) Nuke and Skate3Improved: state 13, then the process dies

Lu:
- `t15` (Skate3Improved, stamp `.9`): the loading screen stays up in state 13 and `rc2_null_guard` reaches #16385. The
  process then dies with SIGSEGV at `e+0x1f15318`.
- `t18` (Nuke, stamp `.10`): the same shape. The guard climbs steadily, then the process dies with no signal line.
- The merge of `t17` (stamp `.10`) gives every PC depot of the five maps its PS4 depot: Nuke 3 for 3, Skate3Improved 13
  for 13. The `not on PS4: resource … (type 73312045)` lines listed those depots anyway. From stamp `.12` the log
  leaves out the depots it swaps.
- Compared with Bo2 and the bedroom, which reach the game:
  - Nuke loses 3 more shader bytecodes (`0E2B02F7`): `c716e5e7…`, `f548fc91…`, `fa0a3d77…`.
  - Skate3Improved loses 15 more. They include `c716e5e7…` and `f548fc91…`.
  - Skate3Improved also loses the EBX `effects/gestures/emittergraphs/eg_gesture_spookydance_smoke_flipbook` and its two
    `78791C75` resources.
  - Both lose the same 52 shader states as every map (see (a)).

Déduit, not tested: the materials that name those PC-only bytecodes have no PS4 shader. That would fit the NULL
descriptors climbing in the two maps that die, not in the others. **à vérifier**.

## IDA (1.29)

| IDA | name | first 16 bytes | role | confidence |
|---|---|---|---|---|
| `0x858B6E0` | `rs_shader_block_depot_manager_ctor` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` | ShaderBlockDepot manager constructor (`shaderBlockDepotRegistrationQueue`, vtable `off_C127E90`, global `qword_CDE06C0`) | probable |
| `0x85B5441` | (init block, no function) | `48 8d 0d db cb 1e 02 66 c7 40 18 00 00 48 89 c6` | registers the "ShaderBlockDepot" resource handler: hash `0xEA5E198F`, category "Misc", vtable `off_C128268`, global `qword_CDE05B0` | probable |

No ReSkate `addr::` entry for either. The strings `variationdb`, `shaderstate` and `materialgrid` are not in the eboot:
the game does not build these names from literals. Nothing is hooked or patched.
