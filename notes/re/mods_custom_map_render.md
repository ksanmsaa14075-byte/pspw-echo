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

The merge cannot fix this: it needs the map's shader states compiled for PS4 (or a remap onto existing PS4 shader
states, not studied). Confidence: **sûr** at the data level (host tools), not tested in IDA.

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

## IDA (1.29)

| IDA | name | first 16 bytes | role | confidence |
|---|---|---|---|---|
| `0x858B6E0` | `rs_shader_block_depot_manager_ctor` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` | ShaderBlockDepot manager constructor (`shaderBlockDepotRegistrationQueue`, vtable `off_C127E90`, global `qword_CDE06C0`) | probable |
| `0x85B5441` | (init block, no function) | `48 8d 0d db cb 1e 02 66 c7 40 18 00 00 48 89 c6` | registers the "ShaderBlockDepot" resource handler: hash `0xEA5E198F`, category "Misc", vtable `off_C128268`, global `qword_CDE05B0` | probable |

No ReSkate `addr::` entry for either. The strings `variationdb`, `shaderstate` and `materialgrid` are not in the eboot:
the game does not build these names from literals. Nothing is hooked or patched.
