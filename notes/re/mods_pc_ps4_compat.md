# mods — which PC ReSkate mods can work on PS4 1.29? (phase 0, draft)

Question: can a Thunderstore `reskate` package built for PC (Skate.exe 0.32.2, ReSkate Studio) be loaded by the PS4 game
(1.29, Gen4b) through the Patch layer that the plugin already mounts (`mods_layout_mount.md`, `mods_vfs_mounts.md`)?
Answer per content type, with byte evidence.

Confidence: **probable** for the file-format findings (read from the files themselves, PS4 side read-only over FTP).
Nothing was loaded on the console. No mod was converted.

## Samples (Thunderstore, community `reskate`)

| Package | Version | Type | Content |
|---|---|---|---|
| `porschefan-Arcteryx_Beanie_Pack` | 1.2.0 | cosmetic | `layout.toc`, `initfs_win32`, `Win32/items.toc`, `Win32/configurations/layout/initialinstallpackage/cas_01.cas` (14.2 MB), `.reskate-studio-patch` |
| `Big6-Doomspire_Brickbattle` | 1.0.2 | map | `reskate-levels.json`, `reskate-build.json`, `layout.toc`, `initfs_win32`, `Win32/globals.toc`, `Win32/levels/game/dingolevel_root/dingolevel_root.toc`, `Win32/levels/game/dingolevel_reskate_doomspire_brickbattle/*.toc`, `cas_01.cas` in `initialinstallpackage` (8.1 MB) and `defaultinstallpackage` (14.8 MB) |
| `OrdinaryCoconut-Truck_Tightness_and_Wheel_Size` | 1.1.5 | Luau plugin | `reskate-plugin.json` (api 1, entry `plugin/main.lua`, side `client`), `plugin/*.lua` (8 files, `main.lua` 1246 lines). No game data |

`.reskate-studio-patch` reads `ReSkate Studio native Patch v1` and `skate_sha256=fbce74d5…b8f9`, the hash of the PC
`Skate.exe`. The package is tied to the PC build.

PS4 side: `/mnt/sandbox/CUSA37423_000/app0/Data/`: `layout.toc` (14655), `initfs_Gen4b` (743439), `chunkmanifest`, and
`Gen4b/configurations/layout/initialinstallpackage/cas_01..49.cas` (no `cas_16`, no `cas.cat`). The PS4 TOCs come from
`/data/OrbiSkate/probe/`.

## Verdict

| Content | Verdict | What is needed |
|---|---|---|
| Container (layout.toc, TOC, CAS, bundle manifest, CAS block compression) | conversion (easy) | Rename `win32/` to `gen4b/` (bundles, superbundles, platform-named assets) and rebase every bundle onto the PS4 base bundle (see "Merge model") |
| Platform-neutral EBX (items, item collections, shader params, blueprints, UI) | ok, bytes as-is | Only the bundle around them changes |
| Textures (`0x6BDE20BA` header + pixel chunk) | conversion (medium) | GNM tiling of every mip, mip sizes padded to a tile, flag `0x800`, new chunk size. Texture EBX also differs (open question) |
| Meshes (`MeshSet 0x49B156D4` + geometry chunks) | conversion probably not needed for geometry; to verify | Same resource size and meta on both platforms; 352 base chunks byte-identical. 155 of 329 base MeshSets differ by sha1, cause unknown |
| Custom maps | conversion (heavy) | All of the above plus shader lookup tables, a shader block depot, physics/collision, and a new superbundle in the PS4 layout. Per-map work, not "as-is" |
| Luau plugins | PC seulement for now | Lua sources are platform-neutral, but they need ReSkate's Luau host and its `reskate.*` API (about 15k lines of C++ plus game hooks). Porting that host is its own project |

## Evidence

### 1. Layout and TOC container

- `layout.toc` (DbObject) has the same keys on both platforms: `superBundles`, `fs`, `head`, `layeredInstallChunkFiles`,
  `unlayeredInstallChunkFiles`, `installManifest`, `meta`.
- Differences: `head` PC 625200, PS4 599081; `fs` `initfs_Win32` vs `initfs_Gen4b`; superbundle prefix `win32/` vs `gen4b/`.
- Identical on both: install chunk `initialinstallpackage` id `340e66f41d1857a9dda47490af2fa39e`, persistentIndex
  -1132403047 (= 3162564249, the `installChunk` field of CAS ids); `defaultinstallpackage` id `5bdc6cd7c7c68958ea5642f1e578e2e2`
  (2016875820); `pipelineCodeChangelists` `'29544144'`; `bundleFormat` 2651454669.
- Language install chunks differ: PC `initialinstallpackage/br`, PS4 `initialinstallpackage_br`, and the ids differ in one
  byte (`…8546…` vs `…8543…`).
- The PS4 superbundle list matches PC 1:1 once the prefix is renamed. The map's `layout.toc` adds one superbundle,
  `win32/levels/game/dingolevel_reskate_doomspire_brickbattle/…`, to `defaultinstallpackage` (24 superbundles become 25).
- `initfs_win32` in both mods is 743439 bytes, the same size as the PS4 `initfs_Gen4b` (content not compared).
- TOC body: mods use flags 3 (plain names; 0 for the level TOC); PS4 uses flags 4 (Huffman names). Same big-endian
  header and the same bundle/chunk tables. Whether the PS4 reader accepts flags 3 is untested.
- Bundle manifest: binary bundle, magic `0xED1CEDB8 ^ 0x7065636E`, little-endian on both platforms.
- CAS block compression: the beanie CAS is raw (`00 01 00 00 00 71 00 00`: kind 0); the map CAS is Kraken
  (`0000 1aa6 1170 12f0`: kind 0x11). Every PS4 block read here is kind 0x11 (17). The PS4 game already decodes Kraken
  (`assets_oodle_decompress.md`). Compression needs no conversion.

### 2. Merge model: why "as-is" is impossible

A mod TOC bundle is a **full copy** of the base bundle. Its file table mixes:

- base entries: CAS id `patch=False`, `installChunk=3162564249`, archive 25..49, **byte offset into the PC game's CAS**;
- mod entries: `patch=True`, archive 1 (the mod's own `cas_01.cas`).

Example: beanie `items.toc` has 2 bundles and 33 mod-CAS chunks; its base refs point into PC archives 34/38/45/46/47/49.
The map level TOC has 43 bundles and 44040 chunk entries, mostly base refs into `defaultinstallpackage` 25/26/27 and
`initialinstallpackage` 42/45/49, plus 1439 files in the mod CAS.

The PC offsets mean nothing in the PS4 CAS files. So every mod bundle must be **rebuilt on PS4 data**:

1. Start from the PS4 bundle (`gen4b/<same name>`, PS4 TOC + PS4 manifest).
2. Add or replace the mod's patch assets (key: kind + name), as ReSkate's `mod_merge_combine.cpp` does between mods.
3. Keep PS4-only assets: `_gen4b_metricsasset`, `…_networkregistry_gen4b`, `…/meshvariationdb_gen4b`. The mod's
   `_win32_metricsasset` and other Win32 assets are dropped.

This is the same combine step ReSkate already runs, with the PS4 bundle as the base. The PC-side tool (`pc/modmerge/`,
not written yet) fits it; see `mods_toolchain_cpp.md` for the alternative of building the merge into the plugin.

### 3. EBX: platform-neutral EBX is byte-identical

Bundle `characters/maincharacters/generic/cas/clothing/unlicensed/generic/accessories/headwear/hat/beaniewatch/2023/colorways/gen_hat_beaniewatch_00012_ap_cas_main_bundlereftable`,
PC copy from the mod vs PS4 copy (`items.toc`, `cas_45.cas` @ 671958089, 5738 bytes):

| Kind | Same sha1 | Differs | Missing on PS4 | Mod patch |
|---|---|---|---|---|
| EBX | 28 | 4 (texture EBX) | 1 (`_win32_metricsasset`) | 34 |
| Resource | 0 | 4 (textures) | 0 | 17 |
| Chunk | 0 | 0 | 5 (texture chunks, other GUIDs) | 17 |

The 28 identical EBX are shader params, `m_clothinguber`, `headwear_m_parent`, `gen_hat_beaniewatch_m`, `_00012_ap`
(4514 bytes) and `bundlereftable(_blueprint)`. Identical bytes mean identical partition header, type GUIDs and field
layout for these types between PC 0.32.2 and PS4 1.29. So the mod's own EBX (`items/cust_hats/own_*_beanie`,
`*_ap`, `textureedits/…`, item collection `0.29.0_itemcollection`) are expected to load as they are.

Large bundle `characters/customization/configs/cas_main_sharedbundle` (base entries only):

- EBX: 9960 same, 7011 differ, 5 missing. The differing EBX are texture-like names (suffixes `lrg` 2937, `00001` 889,
  `c` 201, `msk` 157, `thumb` 88) and `mesh` (155).
- Resources by type (same / differ / missing on PS4):
  `0x6BDE20BA` texture 0 / 6808 / 16; `0x49B156D4` MeshSet 174 / 155 / 0; `0x93AFACC3` 55 / 0 / 0;
  `0x7DD4CC89` 4 / 0 / 0; `0x78791C75` 0 / 38 / 4; `0xB2C465F6` 0 / 25 / 0; `0x428EC9D4` bundle ref table 0 / 1 / 0;
  `0x0E2B02F7` 0 / 0 / 38; `0x2FEC6526` and `0x73312045` 1 missing each.
- Chunks: 352 same GUID **and** sha1, 514 missing (other GUIDs on PS4: texture chunks are re-cooked per platform).

### 4. Textures: same format, GPU layout

`gen_hat_beaniewatch_00012_c`, 180-byte header (CAS block decoded), PS4 base vs mod patch texture of the same kind:

| Field | PS4 | PC mod |
|---|---|---|
| resource meta | `0c000000 01080000` | `0c000000 01000000` |
| format ordinal | 67 (BC7) | 67 (BC7) |
| flags | `0x801` | `0x1` |
| size, mips | 1024x1024, 11 | 1024x1024, 11 |
| extra bytes | `030b000002010000` | `030b000002010000` |
| mip sizes | 1048576, 262144, 65536, 16384, 4096, 1024, **1024, 1024, 1024, 1024, 1024** | 1048576, 262144, 65536, 16384, 4096, 1024, **256, 64, 16, 16, 16** |
| chunk size | 1402880 | 1398128 (= linear sum) |
| CAS block | Kraken (kind 0x11) | raw (kind 0) |

Same pattern for BC1 (format 54): PS4 mip sizes stop at 512 bytes and the chunk is 701440 instead of a linear 699064.
512 bytes (BC1) and 1024 bytes (BC7) are one 8x8-block micro tile: every PS4 mip is padded to a GNM tile. Bit `0x800`
in the flags (and in the resource meta) marks the PS4 layout.

Format ordinals are the `RenderFormat_` enum, in the same order in eboot 1.29 (129 `RenderFormat_*` strings in IDA,
index = ordinal) and in Skate.exe (`strings`): 54 BC1_UNORM, 62 BC4_UNORM, **63 BC5_UNORM**, 64 BC6U_FLOAT,
67 BC7_SRGB. Custom maps hold BC5 textures (normal maps: Mirage 120, Nuke 221, Bo2_Grind 231, Skate3Improved 26,
bedroom 1). Leaving them out crashed the level load at e+0x7b278aa, on the texture size of an unresolved texture
handle. BC5 is 16 bytes a block and tiles like BC3: the merge converts it since 2026-11-23 (confidence: probable,
not yet seen in game).

The plugin already proves that the PS4 pixels are GPU-tiled: `src/features/assets/game_textures.c` reads loadscreen
textures and keeps the `1d-thin/blocks` layout (klog: `[4] layout 1d-thin/blocks kept`, roughness 2083461 vs linear 4068015).

Conversion per texture: tile each mip with opengnm's `gpuaddr` (`tools/opengnm`, MIT, already used by the plugin),
pad each mip to a tile, rewrite mip sizes, chunk size and flags `|= 0x800` in the header and meta. The tile mode per
texture (1D thin vs 2D thin, by size) is still to be determined. Texture EBX also differ (same size, 1070/1084 bytes,
different sha1): open question below.

**Converter (`src/modmerge/resource/texture_ps4.cpp`, host-checked 2026-11-22):** every mip tiled `THIN_1D_THIN`
with the BC blocks as elements and padded to a micro tile. On the PS4 base tattoo texture, converting its linear
bytes back gives the PS4 data byte for byte, header from 0x08 included. Header changes: mip sizes at 0x38, per-slice
total at 0x74, flags `|= 0x800` at 0x14 (and meta bytes 4-5), and at 0x00/0x04 the compressed offsets of the CAS
blocks holding mips 1 and 2 (raw 64 KiB blocks, 8-byte header each). Bytes 0x24-0x27 have the same distribution on PC
and PS4 (`02020100`, `02010000`, `00000000`): kept.

Texture chunks in a bundle: `logicalOffset` 0 holds the whole texture. A non-zero one is the offset of a mip, and the
bundle holds only the tail mips (the TOC chunk holds the whole). PC tails are not padded (BC1 mip 8 = 8 bytes). PS4
rule, checked on the tattoo (PC tail at 1398016 = PS4 1398784, same bytes): new `logicalOffset` = PS4 offset of the
same mip, `logicalSize` = `originalSize` = the PS4 bytes from that mip to the end. A bundle's `chunkMetadata`
(native_db, root `chunkMeta`) holds one child `{h64, meta{firstMip}}` per bundle chunk, in chunk order. The merge
copies the mod's child as it is.

2D arrays (type 3): the depth field 0x1a repeats the slice count (SmokeyBundle: 15 BC7 arrays of 2 slices). They are
converted slice by slice, mip-major, as on PC. **validé console** (2026-11-22, commit `99f4786`): `smokeysweater`,
a BC7 array of 2 slices, shows its pattern correctly in the clothes menu. On the console the merge took 14 s and wrote a
219 MiB patch archive. The merge heap's "max" read 65484 KiB of its 64 MiB (65536 KiB). This may be the mspace footprint rather than the
bytes in use. Check the headroom before adding more mods.

### 5. Meshes

- MeshSet resources keep the same size and meta on both platforms, even when the sha1 differs.
  Examples (PC / PS4): `cmn_prp_own_bk_rails_flatrailsquarelong_mesh` 3408 / 3408, meta `b00c0000 94000000` on both
  (sha1 differs); `cmn_prp_own_bk_props_urban_bikerack_ushort_mesh` 3200 / 3200, meta `f00b0000 90000000` (same sha1).
- 352 chunks of the shared bundle have the same GUID and the same sha1 on PC and PS4. Texture chunk GUIDs all differ
  (section 3), so these are probably geometry (vertex/index) buffers: buffers are not tiled, so geometry is
  probably platform-neutral. Not verified chunk by chunk.
- The 155 differing MeshSets were not explained: the PC base bytes are not available here (only offsets into the PC
  CAS). This could be a 0.32.2 vs 1.29 version difference or a platform field.

### 6. Custom map (Doomspire Brickbattle)

Patch (mod-CAS) assets per TOC:

| TOC | Mod EBX | Mod resources | Mod chunks | Base refs |
|---|---|---|---|---|
| `globals.toc` | 7 (ui 5, levels 2) | texture 2, `0x93AFACC3` 1 | 2 | 8021 EBX, 7689 res, 8 chunks |
| level TOC | 572 (ui 501, world 64, levels 7) | texture 265, `0x93AFACC3` 248, physics `0x41759364` 17, MeshSet 7, shader block depot `0x73312045` 1 | 286 | 59513 EBX, 30186 res, 8733 chunks |
| `dingolevel_root.toc` | 1 | programLookup `0xE2E6955B` 1, textureLookup `0x2D254A89` 1 | 0 | 4449 EBX, 40906 res, 1280 chunks |

What a PS4 map needs on top of the cosmetic case:

- 265 textures to tile (section 4).
- `0x93AFACC3` is byte-identical between platforms in the shared bundle (55/55): probably as-is.
- Shader lookup tables (`shader_lookup.h`): ReSkate's merge rows alias **shader programs the base already ships**, so
  the PS4 rows could be re-made against the PS4 base tables. The program indices must be checked against the PS4 tables.
- Shader block depot `0x73312045`: present in the PC base shared bundle, missing from the PS4 one. Its PS4 form is unknown.
- Physics `0x41759364` (material grid + collision, `material_grid.h`): format on PS4 not checked.
- The new superbundle (`gen4b/levels/game/dingolevel_reskate_…`) must go in the PS4 `layout.toc` of the Patch layer,
  and the level must be reachable from the menu (`reskate-levels.json`: asset path and start point `DefaultStartPoint`).

State in the plugin (2026-11-22): the merge reads every enabled mod's `reskate-levels.json` (`src/modmerge/vfs/levels.cpp`)
and writes the maps to `<patch>/levels.txt`; `travel.c` lists them after the map extras and the overlay shows them in
the CUSTOM MAPS row. The merge now writes a map's new superbundle as a whole TOC (flags 0) of the patch, its base refs
resolved by name (EBX, resources) or guid (chunks) against the PS4 superbundles, and registers it in `superBundles` and
in its install chunk's `superbundles` list (`notes/re/mods_new_superbundle.md`). Still left out: physics, the shader
block depot and the shader lookups (no PS4 form). Not tested on the console.

### 7. Luau plugins

- `reskate-plugin.json`: `api 1`, `side client`, permissions `board`, `skater.read`, `skater.control`, `world.raycast`,
  `skater.animation`, `session.read`, `menu`, `storage`, `console`, `mods.read`, `overlay`.
- API calls used by the sample (counted in `plugin/*.lua`): `reskate.console.print` 19, `reskate.time.now` 8,
  `reskate.board.scale` 7, `reskate.skater.joint` 6, `reskate.world.raycast` 4, `reskate.storage.get/set`,
  `reskate.physics.tune/tuning/find`, `reskate.skater.pose/telemetry/set_velocity/wipeout`, `reskate.board.*`,
  `reskate.animation.trick`, `reskate.menu.page`, `reskate.ui.toast`, `reskate.mods.installed`, `reskate.session.active`.
- PC host: `reference/ReSkate/Extension/Plugins/` (plugin_vm, plugin_runtime, plugin_api_*: about 15k lines with
  `Extension/Scripting`) and `External/luau` (Ast, Compiler, VM; interpreter, no JIT needed, so no RWX memory on PS4).
- The Lua is portable. The host is not: each API family needs game functions and structure offsets found in the PS4
  eboot (board scale, skater joints, physics tuning, raycast). Verdict: `PC seulement` until the host is ported,
  then "as-is" for plugins that only use ported APIs.

## Open questions

1. Texture EBX: same size (1070/1084), different sha1. Which fields differ? (Probably a platform hash or the resource id.)
   It decides whether a mod's own texture EBX can stay as-is.
2. Tile mode per texture size and per mip on PS4 (1D thin vs 2D thin, PRT): read on more base textures.
3. Why 155 of 329 base MeshSets differ while their size and meta match. Needs PC base bytes, which are not in the repo.
4. Does the PS4 TOC reader accept flags 3 (plain names) and 0, or must the converter write Huffman names (flags 4)?
   Probable yes: `0x7D093E0` reads the Huffman words only when `flags & 4`, and `0x7CB8A60` stops at a TOC with
   `flags & 3 == 0` (`mods_new_superbundle.md`). Not yet seen on the console.
5. Shader block depot `0x73312045` on PS4, and physics `0x41759364` layout: needed for maps only.
6. Language install chunks (`initialinstallpackage/br` vs `_br`, ids differ by one byte): needed only if a mod touches
   localized bundles.

## Scratch tools (not in the repo)

Scratchpad `ana/`: `fb.py` (layout/TOC/region/binary bundle/CAS decode), `modassets.py` (mod bundles and patch assets),
`ps4.py` (FTP range reads of PS4 CAS, read-only), `cmpbundle.py` (PC vs PS4 bundle diff), `tex.py` (180-byte texture header).
