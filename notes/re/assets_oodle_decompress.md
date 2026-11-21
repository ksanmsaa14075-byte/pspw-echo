# OodleLZ_Decompress (1.29) and the game's own textures

- Reference: `Engine/Resource/cas_codec.cpp` (`read_block`, `oodle_decode`), `Engine/Vfs/game_textures.cpp`,
  `Extension/Assets/map_icons.cpp` (`game_picture`), `Engine/Game/Build/20260929/ui_textures.h` (`map_pictures`).
  PC loads Oodle from the game's `oo2core` DLL; on PS4 Oodle 2 is linked into the eboot.
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea - `0x400000`).
- Confidence: `probable` (shape of the signature and its only caller match; nothing called on the console yet).

## Function

| Name | IDA ea | `addr.h` | First 16 bytes |
|---|---|---|---|
| `rs_oodle_lz_decompress` (was `sub_4CAC00`) | `0x4cac00` | `0xcac00` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 e4` |

Evidence:
1. Its error strings are Oodle's own (`v:\devel\projects\oodle2\core\oodlelzcompressors.cpp`, `OodleLZ_Decompress`,
   `asked for invalid decompressed size (<=0)`, `decoder memory given, but too small!`), all referenced from this one function.
2. 14 parameters, System V: `compBuf, compBufSize, rawBuf, rawLen, fuzzSafe, checkCRC, verbosity, decBufBase, decBufSize, fpCallback,
   callbackUserData, decoderMemory, decoderMemorySize, threadPhase` = Oodle 2's `OodleLZ_Decompress`.
3. One caller, `sub_7CEBF90` (`0x7cebf90`, the CAS chunk decode): it passes `fuzzSafe=1, checkCRC=0, verbosity=0,
   decBuf*=0, threadPhase=3` and its own decoder memory. ReSkate PC passes the same values with a null decoder memory
   (`oodle_decode`): `decode(in, inSize, out, size, 1, 0, 0, 0, 0, 0, 0, 0, 0, 3)`, the output padded to
   `max(OodleLZ_GetDecodeBufferSize, size + 0x40000)`. Returns the decoded size.

Not a patch: the plugin would only call it, on its own thread, with its own buffers (no game state). This is an exception to the
rule "game functions only from client_tick": to be agreed before it is done.

## What the PS4 data looks like (`game/uroot/Data`, checked with a Python reader, 2026-10-29)

- `Gen4b/globals.toc`: same envelope as PC (`00 d1 ce 01`, 0x22c bytes, big endian, flag 4 = Huffman names). Bundles are
  `gen4b/...` (PC: `win32/...`). The five loading screens are `gen4b/ui/foundations/loading/loadscreen/loadscreen_<x>_widget_bundle`
  with `<x>` = `bam` (San Vansterdam), `isleofgrom`, `stadium` (Stadium 1), `stadium_nanaimo` (Stadium 2), `megapark` (resort).
- The bundle region has no inline manifest: its first file is the manifest, in
  `Gen4b/configurations/layout/initialinstallpackage/cas_45.cas` (install chunk `3162564249`, archive 45), not compressed,
  little endian (`0xed1cedb8`).
- Textures: same names as PC, e.g. `ui/textures/screens/loadscreen/img_loadscreen_sanvan_1440_1280_720` (resource type
  `0x6bde20ba`, meta `0c000000 09080000 ...`), `..._gromday_...`, `..._stadium_default_...`, `..._stadium_nanaimo_...`,
  `..._summercamp_default_...`.
- Payloads are CAS blocks: `decodedSize u32 BE`, `compression u8` (`0x11` = Oodle), flags/size, then data. The 180-byte header of
  the San Vansterdam 1280x720 texture is stored in 71 bytes: Oodle needed even for the header.

## Next

1. Find where the pixels are (chunk guid in the texture header, `globals.toc` chunk table or the bundle) and the texture format.
2. PS4 textures are tiled: `opengnm` (already in the plugin) undoes it.
3. Port the reader to the plugin (own thread), then BC decode, atlas, as ReSkate `menu_map_pictures.cpp`.

## Mod merge (src/modmerge/resource/cas_codec.cpp, commit 56533a3)

- Console 2026-11-21 (build 19:51:24 UTC), lu dans le log: thread `modmerge_cas`, `globals.toc read, 14 bundles, 795
  chunks, hashes resolve`; `chunk ec6d9f08-3ef2-f4c4-35dd-39b5bd39753f: 1544 encoded -> 4096 bytes, raw re-encode
  decodes the same`; `CAS decode 32 of 32 chunks, 1430528 bytes`. Same call shape as game_textures.c, size + 0x40000
  padding, the plugin's own thread and buffers.
