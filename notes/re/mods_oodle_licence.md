# Oodle in the mod pipeline: who decodes, who encodes, under which licence

- Status: draft research note (2026-11-20). Not legal advice. Nothing here is console-tested.
- Question: the Launcher is a separate process with no access to the eboot's Oodle. Can it decode (and encode) Oodle
  CAS data with open-source code that is compatible with GPL-3.0?

## 1. What the game uses

- CAS block header (ReSkate `Engine/Resource/cas_codec.cpp` `read_block`, same on PS4 in `src/features/assets/game_textures.c`
  `cas_decode`): `decodedSize u32 BE`, `compression u16` (low 7 bits = type), `encodedSize u16 BE` + 4 bits from the flags.
  Types handled by ReSkate: `0x00` raw, `0x02` zlib, `0x09` LZ4, `0x0F` zstd, `0x11` Kraken, `0x15` Selkie, `0x19` Leviathan.
- PS4 data seen so far (`notes/re/assets_oodle_decompress.md`): Oodle blocks are `0x11` (Kraken); the bundle manifest in
  `cas_45.cas` is stored raw. Selkie/Leviathan were not seen on PS4 but nothing rules them out.
- The 1.29 eboot links Oodle 2 statically. Its strings name the codecs `Kraken`, `Mermaid`, `Selkie`, `Hydra`, `Leviathan`
  (`0xa464ec5..0xa464ee9`). The 21 `v:\devel\projects\oodle2\core\*` source paths it embeds are all decoder files
  (`oodlelzcompressors.cpp`, `newlz*.cpp`, `*_decode_parse_*.inl`, `lzb_decode_inner*.inl`, `oodlemalloc.cpp`, ...): no
  encoder file, no `OodleLZ_Compress` string. The game most likely ships the decode-only Oodle Core, so **the plugin can
  decode with the game but cannot compress with it** (inference from strings, not proven by xrefs).
- `rs_oodle_lz_decompress` (`0x4cac00`) has one caller, `sub_7CEBF90`; that function also has a memcpy-only branch, consistent
  with stored chunks.

## 2. Does ReSkate need an encoder?

No, not strictly. `encode_cas` (`Engine/Resource/cas_codec.cpp`) compresses with Kraken level 4 by default
(`CasEncodeOptions{compression = kraken}`), but:

- `CasCompression::raw` (`0x00`) is a supported option;
- every block that does not shrink is already written raw: "A block that did not shrink is stored raw, exactly as the game does";
- the PS4 game itself stores the bundle manifest raw, and the plugin's own reader handles type `0x00`.

So merged data can be written as raw CAS blocks (64 KiB max per block, as `encode_cas` does). Cost: bigger files in
`/data/OrbiSkate/`. To confirm on console: one modded chunk written all-raw, loaded by the game.

## 3. Open-source decoders

All repos cloned read-only into the session scratchpad (`oodle/<name>/`), nothing built or run.

| Project | Licence (as found in the repo) | Decodes | Encodes | State | Fit for the Launcher (C/C++, OpenOrbis clang) |
|---|---|---|---|---|---|
| [powzix/ooz](https://github.com/powzix/ooz) | No `LICENSE` file, no licence in README, GitHub reports none. `kraken.cpp` header: "This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version." `lzna.cpp`, `bitknit.cpp`: no header. | Kraken, Mermaid, Selkie, Leviathan (all in `kraken.cpp`), LZNA, Bitknit | Only through `oo2core_7_win64.dll` (`LoadLibraryA`) | Last commit 2019-02-11 | Good. ~4.1k lines of C-style C++, SSE2 only (no AVX). Needs a tiny shim: `Windows.h`/`tchar.h`/`intrin.h`, `_BitScanReverse/_BitScanForward` -> `__builtin_clz/ctz`. Drop `main()` and the DLL loader. README: "not fuzz safe, so please trust the input". |
| [rarten/ooz](https://github.com/rarten/ooz) | No `LICENSE`. Decoder = powzix `kraken.cpp` (GPLv3+). **All encoder files** (`compr_kraken.cpp`, `compr_mermaid.*`, `compr_leviathan.cpp`, `compr_entropy.*`, `compr_tans.cpp`, `compr_multiarray.cpp`, `compr_match_finder.*`, `match_hasher.h`) start with: "This file is not GPL. It may be used for educational purposes only." | same | Kraken, Mermaid, Selkie, Leviathan | Last code commit 2019-04-22 | Decoder: as powzix. **Encoder: not usable**, its own header forbids distribution use and is GPL-incompatible. |
| [baconwaifu/ooz](https://github.com/baconwaifu/ooz) | Fork of rarten, no `LICENSE`, same "not GPL ... educational purposes only" headers on the same encoder files. | same | same (same restriction) | Last commit 2021-02-17 | CMake shared lib, decode split into files. `OODLE_ENABLE_AVX2` defaults **On**: must be off for PS4 (Jaguar has no AVX2). Nothing gained over powzix for decode-only. |
| [lvlvllvlvllvlvl/oozextract](https://github.com/lvlvllvlvllvlvl/oozextract) | `Cargo.toml`: `license = "MIT"`; no `LICENSE` file; GitHub reports none. Same tagline as ooz and an `ooz` module: very likely a Rust port of ooz, so the MIT label is doubtful (port of GPLv3+ code). Either way compatible with GPL-3.0. | Kraken, Mermaid, Selkie, Leviathan, LZNA, Bitknit, LZB16 | No | Active: 0.5.7 on 2026-10-27; recent fixes (`kraken-restart`, `single-symbol-huffman`, `lzb16`) mean plain ooz may miss some streams | Rust (deps `bytes`, `wide`, `futures`, ...). No practical Rust std target for the OpenOrbis Launcher. Useful as a reference for ooz bug fixes, and for PC tools. |
| [sehnryr/oozle](https://github.com/sehnryr/oozle) | `LICENSE` = GPL v3; `Cargo.toml` `GPL-3.0-or-later` | ooz wrapped for Rust | No | Archived (last push 2024-02-07) | No. |
| [domdfcoding/kraken-decompressor](https://github.com/domdfcoding/kraken-decompressor) | GitHub: GPL-3.0 | Python binding of ooz | No | Updated 2026-09 | No (Python). |

There is no open-source Oodle **encoder** that can be shipped in a GPL-3.0 project. The only official source is the
Oodle SDK in Unreal Engine, under the UE EULA ([Epic blog](https://www.unrealengine.com/en-US/blog/oodle-now-free-to-use-in-unreal-engine-via-github)),
which is not GPL-compatible. Epic had a repo of "Oodle src extracted from Unreal Engine" removed for that reason
([DMCA 2022-10-13](https://github.com/github/dmca/blob/master/2022/10/2022-10-13-epic-games.md)).

## 4. Licence compatibility and legal risk (facts, with sources)

- ooz's `kraken.cpp` is GPLv3-or-later: compatible with OrbiSkate's GPL-3.0. Keep its copyright header verbatim.
  `lzna.cpp`/`bitknit.cpp` have no notice; not needed for CAS types `0x11/0x15/0x19`, so leave them out.
- 2016-08-30: RAD Game Tools sent a DMCA notice against `github.com/powzix/kraken` (the predecessor of ooz), stating
  "The user obtained an illegal copy of our product and then directly decompiled it, and slapped a GPL license on his copy"
  ([notice](https://github.com/github/dmca/blob/master/2016/2016-08-30-Oodle.md)).
  RAD **retracted** it on 2016-09-05: "I confirm that I wish to retract the takedown notice."
  ([retraction](https://github.com/github/dmca/blob/master/2016/2016-09-05-Oodle-retraction.md)).
- `powzix/ooz` (2019) and its 69 forks are still online as of 2026-11-20; no notice against them was found in
  [github/dmca](https://github.com/github/dmca).
- 2020-11-30: RAD had the `oo2core_8_win64.dll` binary removed from a third-party repo ("we just want our binaries removed")
  ([notice](https://github.com/github/dmca/blob/master/2020/11/2020-11-30-Oodle.md)). Lesson: never ship or download
  RAD/Epic binaries; ReSkate PC loads the DLL from the user's own game install, OrbiSkate calls the copy inside the eboot.
- Epic acquired RAD in January 2021 ([Epic news](https://www.epicgames.com/site/news/epic-acquires-rad-game-tools)); Oodle
  is still sold separately.
- Patents: none found in a quick search (not a freedom-to-operate check). Trademark: no registered "Oodle" mark found on
  [Justia's RAD listing](https://trademarks.justia.com/owners/rad-game-tools-inc-954753) (BINK, PIXOMATIC only); still, do not
  brand anything with "Oodle"/"Kraken", only name them descriptively.
- Residual risk: RAD's 2016 claim (decompiled from an illegally obtained SDK) was withdrawn, not tested. Using ooz is the
  same exposure as every Frostbite/UE modding tool that uses it; it is not zero.

## 5. Recommendation

1. **No encoder.** Write merged chunks as raw CAS blocks (`0x00`). No third-party encoder is GPL-usable and the game itself
   has no compressor to borrow.
2. **Decoding of vanilla data, preferred: the plugin.** It already calls the game's own Oodle (`oodle_lz_decompress`,
   `game_textures.c`), zero third-party Oodle code, zero licence question. The Launcher only prepares (lists/stages mod files);
   the plugin decodes the base chunks it needs and merges or caches them decoded under `/data/OrbiSkate/`. The rule about
   calling game functions outside `client_tick` applies (exception already discussed for `assets_oodle_decompress.md`).
3. **If the Launcher must merge on its own**: vendor only powzix `kraken.cpp` (GPLv3+, decode part), with the shim above,
   SSE2 only, bounds-checked output buffers (not fuzz safe), and check its output against the game's decoder on real PS4
   blocks first (plugin dumps decoded bytes, Launcher compares). Watch oozextract's fixes for streams ooz mishandles.
   Same choice applies to `pc/modmerge/` on PC (CLAUDE.md: merging is done on PC).
