# Custom map load: resources the merge left out (Mirage)

Mod: `anton-CS2_Mirage`, level `levels/game/dingolevel_reskate_de_mirage/dingolevel_reskate_de_mirage`.

## The crash (console log, 2026-11-24, merge stamp `2026-11-24.2`)

```
crash: signal 10 code 3 addr 0x7f278aa ... rip e+0x7b278aa ... rbx 0x98d401b109a6b62c
| calls e+0x7b71e5c e+0x7f15c7b e+0x7b16744 e+0x84bdfcb e+0x620bd0f ...
```

It comes right after client state 5 and the load screen row finder for the Mirage level.

### `rs_image_asset_size` (IDA `0x7F27880`, module offset `0x7B27880`)

First 16 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 50 48 8b`.

```
mov  rax, [rsi]; call [rax+28h]        ; image asset -> its resource ref
mov  rbx, [rax]; and rbx, ~3; jz ...   ; ref -> resource pointer
mov  rax, [rbx]                        ; <- e+0x7b278aa, rbx = 0x98d401b109a6b62c
```

The function fills a float2 with an image's size (resource vfuncs `+0xA0`/`+0xA8`, or the asset's u16 at `+0x30`/`+0x32`).
`rbx` is not a pointer: it is a resource id with its low bits cleared. The scratchpad `dumpps4` (with resource ids)
on the mod's `globals.toc` gives:

```
res M ... 93AFACC3 rid 98D401B109A6B62F ui/reskate/dingolevel_reskate_de_mirage/loadscreen/img_loadscreen (12 @2400152)
```

`98D401B109A6B62F & ~3 = 98D401B109A6B62C`, the loading screen's image set. The merge left it out (type not in
`make_resource`), so the reference kept its raw id and the game read through it. **Any** resource of the mod that the
merge leaves out, and that one of its EBX names, can fault the same way. Confidence: **sûr** (register value =
resource id).

## Types the map ships (its own resources, patch bit set)

| Type | Count | What | Decision |
|---|---|---|---|
| `0x93AFACC3` image set | 1 (globals) | 4 zero bytes in an uncompressed CAS block (`00 00 00 04 00 70 00 04 00 00 00 00`) | as-is. The 55 shared ones are byte-identical PC/PS4 (`mods_pc_ps4_compat.md`) |
| `0x41759364` physics | 107 | PhysicsResource version 2, collision | as-is: layout checked below |
| `0x70C5CB3E` Enlighten | 1 (21.6 MB decoded) | Geomerics data blocks (`GEIW`) | as-is, **à vérifier** |
| `0x73312045` shader block depot | 1 (324 KB decoded) | hash -> offset table, then blocks | as-is, **à vérifier** |
| `0xE2E6955B`, `0x2D254A89` | edits of `dingolevel_root` | program and texture lookup tables | still left out: the PC tables would replace the PS4 game's |

## Physics `0x41759364`: PS4 reader vs PC data

PC layout (ReSkate `Engine/Resource/material_grid.cpp`):
- `+0` version 0/2;
- `+4` magic `0x69AF7015`;
- `+0x0C` part count;
- `+0x30` relative offset of the part table, 72-byte parts, packed material at `+0x40`.

Eboot 1.29:

- `rs_physics_resource_register` `0x76C7FE0`: factory for type `0x41759364` (`mov dword ptr [rax+8], 41759364h` at
  `0x76C8040`). Its vtable is `0xC099918`. The RELRO pointers there are module offsets: add `0x400000`.
- `rs_physics_resource_create` `0x76BC710` (bytes `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec`), factory slot 9.
  - The payload's dword `+0` selects the client and server worlds: 0 = first world only, 1 = second only, 2 = both.
  - It then reads the flags at `+0x20` (`& 4`).
- `rs_physics_add_bodies` `0x76B83F0`: count at `hdr+8`, table at `hdr+0x24+rel`, 76-byte entries. Each entry is read as:
  - `+0` quaternion;
  - `+0x34`/`+0x38`/`+0x3C`: a negative value falls back to world defaults (`[world+0xA08..0xA10]`).
- `rs_physics_add_parts` `0x76B89C0` (bytes `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec`, uses
  `FBPhysicsWorld::allocateShape`): parts = `hdr[3]` (`+0x0C`), table = `hdr + hdr[12] + 48` (`+0x30`), stride
  `v114[18 * n]` = 72 bytes. It reads:
  - the shape type at `+0x24` (switch 0..6);
  - `+0x38`, and `+0x3C` (`0x7FFFFFFF` = none);
  - a second table at `hdr+0x34+rel`.

All 107 of Mirage's physics resources match this layout:
- 1192-byte sample: version 2, magic `0x69AF7015`, 1 body at `0x38` (identity quaternion, `-1.0` at `+0x34..+0x3C`),
  part table at `0xD8`, shape type 5.
- Every one: version 2, the magic, shape type 5, flags `0x20`.
- Material slots 0, 1, 5, 6, 26, 31, 54 and property slot 0. All are below the base grid's 116 slots, so no remap is
  needed (ReSkate's grid combiner is not ported).

Both builds are x86-64 little endian, and the PS4 reads the same header and part fields at the same offsets.

Confidence: **probable**. Not compared with a PS4 base physics resource: `/app0` is only mounted while the game runs.

## To fetch next time the game runs (FTP `/mnt/sandbox/CUSA37423_000/app0/Data/Gen4b/configurations/layout/`)

Offsets are from `scratchpad/ps4/dump.txt`, PS4 BAM TOC.

- A PS4 base physics resource, e.g. `effects/environments/meshes/sm_fx_env_pigeon.physics`: 71 bytes at `219070951`,
  install chunk `2016875820`, archive 23. Compare its header with the PC layout above.
- `lighting/gi/enlighten_bam_menus` (`0x70C5CB3E`): 5939703 bytes at `0`, archive 24 of the same install chunk.
  Compare its first data blocks (`GEIW` signature at `+32`, type word at `+28`, which `0x926B050` checks) with Mirage's.
- `levels/game/bam_levelroot/bam_levelroot_gen4b_shaderstate/shaderblockdepot_2935358401590985547` (`0x73312045`):
  27067 bytes at `871458837`, archive 23. Compare it with the PC one, `..._win32_shaderstate/shaderblockdepot_*`.
