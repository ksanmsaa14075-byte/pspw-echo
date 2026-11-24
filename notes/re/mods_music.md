# Music mods: PC sound data on PS4

Mod studied: `mxtpasontop-soeuretwastingshit` 1.1.1 (ReSkateMusicPacker 0.1.0), 139 songs, "added not replaced".

## What the mod ships

One TOC, `Win32/levels/game/bam_levelroot/bam_levelroot.toc`, one bundle `bam_levelroot/bam_coregameassets`
(a PS4 bundle too), and `cas_01.cas` (552 MB). Its own files (host dump of the TOC and manifest, 2026-11-24):

- EBX: `audio/music/playlist/dgo_mus_playlist` (the game's playlist, modified) and, per song,
  `audio/music/assets/reskate/<song>_nwa` and `<song>_mg` (279 in all);
- resources: 139 of type `0xB2C465F6`, one per `_nwa`;
- TOC chunks: 278, two per song (a ~8-12 KiB one, then the stream, 3-5 MiB).

## Resource 0xB2C465F6 (sound wave)

Decoded (1064 bytes for one song): magic `SBle`, `04 04` version bytes, then `TESD` blocks. Not one of the types the
merge took before (texture, MeshSet, Lua): every one was left out, and the game crashed in BAM on the missing
resources (2026-11-23, b2660d4 then skipped the mod).

## Stream codec

Both chunks of a song carry the same EA audio header `3e 2e e0 10 15 6c 54 08 08 00`. The stream starts with an SPS
header block `48 00 00 0e`. Read as an EAAC header word (`version:4 codec:4 ...`), codec `0xE` is multistream Opus.

Eboot 1.29 strings (IDA): `NarDecoder_MultiStreamOpus` (0xa4e92f3), `NarDecoder_MultistreamOpusUncoupled`
(0xa4e930e), `NarDecoder_Xas` (0xa4e935d), `NarDecoder_EaAtrac9` (0xa4ee856), `MultiStreamOpusDecBase mpMemory`
(0xa4ca3fe), `EA::Audio::Core::EaLayer3Cores`. The PS4 game has the multistream Opus decoder.

## Decision

The merge takes `0xB2C465F6` resources as they are (`soundWaveType`, src/modmerge/vfs/merge.cpp), and the music mod
is merged again.

Confidence: **à vérifier**.
- Not compared yet with a PS4 `SBle` of the same kind: the sandbox (`/mnt/sandbox/CUSA37423_000/app0/Data`) is only
  mounted while the game runs.
- The 25 `0xB2C465F6` of the cosmetics bundle differ between PC and PS4 (mods_pc_ps4_compat.md). If it is only the
  codec (ATRAC9 on PS4), it is content. If the layout differs, the resource needs converting.
