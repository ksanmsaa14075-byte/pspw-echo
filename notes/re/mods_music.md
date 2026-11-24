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

Both chunks of a song carry the same EA audio header word. The stream starts with an SPS header block `48 00 00 0e`.

PS4 compared on 2026-11-24 (game running, FTP `app0/Data`): `audio/music/assets/hiphop_goldenera/..._ntp205_12_nwa`,
resource in `initialinstallpackage/cas_45.cas`, its chunks `a5778d1d-3ea8-b550-b04c-9de431d61d54` (cas_43, stream)
and `b754866f-34f0-fc93-9bb0-d59ee28f7220` (cas_44, small).

- `SBle` resource: same size (1064 bytes) and the same layout, block for block (`TESD` at the same offsets). Only
  values differ (101 bytes: id hash, sizes, chunk GUIDs, a few parameters).
- Chunks: same container. Header word PS4 `3b 2e e0 10`, mod `3e 2e e0 10`; only the codec nibble differs.
  EAAC codec ids (vgmstream numbering): `0xB` EA MP3 on PS4, `0xE` multistream Opus in the PC mod.
- In both, the stream chunk = the small chunk + the stream size the `SBle` names (PS4 1636 + 4927162 = 4928798,
  mod 8572 + 3311621 = 3320193). The mod lists its two GUIDs in the other order (small first): each size sits next to
  its GUID, so it reads the same.

Eboot 1.29 (IDA): the decoder name lookup at 0x14890e0 (hash -> name) knows `NarDecoder_EaMp3`,
`NarDecoder_MultiStreamOpus`, `NarDecoder_MultistreamOpusUncoupled`, `NarDecoder_Pcm16Big/Little`, `NarDecoder_Xas`;
0x14cf360 adds `NarDecoder_EaAtrac9`. `MultiStreamOpusDecBase mpMemory` (0xa4ca3fe) is the Opus decoder's
allocation. The PS4 game has the multistream Opus decoder.

## Decision

The merge takes `0xB2C465F6` resources as they are (`soundWaveType`, src/modmerge/vfs/merge.cpp), and the music mod
is merged again.

Confidence: **probable** (same layout, decoder present). Not tested on the console yet.
