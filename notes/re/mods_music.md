# Music mods: PC sound data on PS4

Mod studied: `mxtpasontop-soeuretwastingshit` 1.1.1 (ReSkateMusicPacker 0.1.0), 139 songs, "added not replaced".

Status (2026-11-24): merged, the playlists show in the music screen, **no sound** when a mod song plays. Cause not
found yet; the SBle bytes and the codec gate are ruled out below.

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

### Parameter tables (IDA 1.29)

A `TESD` block holds 24-byte parameter entries: `u32 hash`, byte 4 = value type (2 int, 5 float, 8 GUID), byte 5 =
storage (0 constant at +8; 1 linear: +8 plus step int16 at +6 times index; 2 array at +16, element size in the high
byte of +6, +8 added to each element). Reader: `sub_1360710(entry, index, count, out)` (IDA 0x1360710).

- `0x4e5b3721` and `0x678c1cbc`: chunk references, value `(slot << 1) | 1` (bit 0 = present). `sub_1503540`
  (IDA 0x1503540) reads both: the slot indexes the GUID array `0xf4369173` (resolved by `sub_1363610`) and the size
  array `0xdc19107b`. `0x4e5b3721` is the small (prefetch) chunk, `0x678c1cbc` the stream chunk. `sub_15044C0`
  (IDA 0x15044c0) reads the same pair with `0xe8e591dd`.
- `0x6cfcce5b`: float tempo (BPM), read by `sub_1503d80` (IDA 0x1503d80) with `0xe8e591dd` and `0xd506d74e`.

PS4 song: `0x678c1cbc` = 1 (slot 0, the stream, 4928798 bytes), `0x4e5b3721` = 3 (slot 1, the small chunk, 1636).
Mod song: `0x4e5b3721` = 1 (slot 0, small, 8572), `0x678c1cbc` = 3 (slot 1, stream, 3320193). Each file is
consistent with itself: the GUID order and the 3/1 against 1/3 values do not matter. No byte rewrite is needed.
Tempo differs (186.9 against 117.0): a song's own value.

## Stream codec

Both chunks of a song carry the same EA audio header word. The stream starts with an SPS header block `48 00 00 0e`.

PS4 compared on 2026-11-24 (game running, FTP `app0/Data`): `audio/music/assets/hiphop_goldenera/..._ntp205_12_nwa`,
resource in `initialinstallpackage/cas_45.cas`, its chunks `a5778d1d-3ea8-b550-b04c-9de431d61d54` (cas_43, stream)
and `b754866f-34f0-fc93-9bb0-d59ee28f7220` (cas_44, small). Both are TOC chunks, as in the mod.

- `SBle` resource: same size (1064 bytes) and the same layout, block for block (`TESD` at the same offsets). Only
  values differ (101 bytes: id hash, sizes, chunk GUIDs, a few parameters).
- Chunks: same container. Header word PS4 `3b 2e e0 10`, mod `3e 2e e0 10`; only the codec nibble differs.
  EAAC codec ids (vgmstream numbering): `0xB` EA MP3 on PS4, `0xE` multistream Opus in the PC mod.
- In both, the stream chunk = the small chunk + the stream size the `SBle` names (PS4 1636 + 4927162 = 4928798,
  mod 8572 + 3311621 = 3320193).

### Decoders in the eboot (IDA 1.29)

- Codec plugin descriptors, by FourCC tag: AT90 `0xc487e60`, EM30 `0xc487e90`, MP30 `0xc487ec0`, MSO0 `0xc487ef0`,
  MSU0 `0xc487f20`.
- Registered at audio init `sub_15F4390`: EM30 at 0x15f4fa8, AT90 at 0x15f4ff5, then an unconditional call at
  0x15f502e to `sub_12E4140`, which registers MSO0 (0x12e4140) and MSU0 (0x12e417f), and MP30 last (0x12e4545).
- Codec nibble to tag: table at `0xa4ce998`, indexed by codec - 1: `0xB` EM30, `0xC` Eop0, `0xE` MSO0, `0xF` MSU0.
  The stream player `sub_133B650` maps codec 13 (ATRAC9) to AT90 in code (0x133bab9), takes the table otherwise,
  then looks the tag up among the registered plugins. No platform or stream-type gate found on that path.
- The Opus decoder is software: `sub_13179A0` ("MultiStreamOpusDecBase mpMemory", vtable `0xBCD5060`).
- Correction: the lookup at 0x14890e0 (table `0xa4ea130`) and 0x14cf360 is a debug hash -> name table
  (`NarDecoder_*` names), not the decoder registry.
- Not examined: the other users of the MSO0/MSU0 immediates (`sub_14e8f30`, `sub_14e93d0`, 0x14f4090, 0x14f4120,
  table `0xa4eeec0` used near 0x14faecb and 0x14fbe07).

Deduced: codec `0xE` streams have a registered decoder on PS4 and no gate keeps them out. Why the mod songs are
silent is still open: the music request path (`_mg` graph), a chunk the game fails to load at runtime, or an Opus
decode or channel-layout failure at runtime.

## Decision

The merge takes `0xB2C465F6` resources as they are (`soundWaveType`, src/modmerge/vfs/merge.cpp), and the music mod
is merged again. No byte rewrite: the SBle is consistent.

Confidence: **probable** (same layout, decoder registered). Silent on the console (2026-11-24).

## To fetch next time the game runs

- `orbiskate.log` and the klog (`nc 192.168.1.178 3232`) captured while a mod song is picked and should play.
- A PS4 song whose stream is Opus (`3c`/`3e`/`3f` codec nibble in the header word), if the game ships one: it would
  show the PS4 game plays Opus music. The `SBle` of a game song in the same bundle as a reference.
- The patch's `bam_levelroot.toc` and the cas entry of one mod song's two TOC chunks (GUIDs from its `SBle`), to check
  that the TOC points at the bytes the mod ships (header word `3e 2e e0 10` at offset 0 of both chunks).
