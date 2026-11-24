# Music mod covers: `vfs:` image links instead of a loopback HTTP server

ReSkate (`Extension/Music/music_artwork.cpp`, `MusicArtworkServer`) serves a music mod's PNG covers from a loopback
HTTP/2 (h2c) server and passes `http://127.0.0.1:47823/music-art/<mod>/<file>` in the playlist and song artwork fields.
The PS4 plugin does not port that server; it passes `vfs:/sony_data/OrbiSkate/mods/<mod>/<file>` instead.

## Why not a loopback server

The plugin cannot listen from the game process. `src/plugin/logo.c` (notification icon) already serves one PNG on
`0.0.0.0:47821`. Read in the console log of 2026-11-24 (the same run that merged the music mod):

```
OrbiSkate: logo: cannot serve the icon on port 47821 (socket 0xe, bind 0x8041010d, listen 0x8041010d)
```

`0x8041010d` = `SCE_NET_ERROR_EACCES`. A bind to `127.0.0.1` gave the same error on 2026-10-25
(`plugin_notification_icon.md`). The socket is created, but the bind is refused on both addresses.

## Image link schemes (eboot 1.29, IDA)

Offsets are IDA addresses (module offset = IDA − `0x400000`). Vtable entries in RELRO are stored as module offsets.

- `rs_image_loaders_register` `0x21E6770` (first 16 bytes `554889e5 41574156 41554154 534881ec`), already seen in
  `travel_location_travel.md`, registers one loader per scheme through `sub_21E7100(table, scheme, loader)`:
  - `http:` and `https:`: the same object, vtable `0xBD96D50`;
  - `vfs:`: vtable `0xBD96E10`;
  - `fb:`, `baseitem:`, `baseitembg:`: not used here.
- `rs_image_loader_vfs_load` `0x2217D80` (vtable `0xBD96E10` slot 2, first 16 bytes
  `554889e5 41574156 41554154 534883ec`):
  1. scans the link to its first `:` and keeps what follows;
  2. opens that path with the VFS open `sub_8DC47A0(qword_CE474C8, 5, path)` (`mods_vfs_mounts.md`); on failure, it
     calls back with no image;
  3. reads the whole file (size from vtable `+0x28`, read through `+0x10`);
  4. hands the bytes to `rs_image_from_bytes` `0x2292DC0`.
- `rs_image_loader_http_load` `0x22156D0` (vtable `0xBD96D50` slot 2) reaches the same `rs_image_from_bytes`
  through `sub_2216230` (call at `0x221587b`, then `0x2216706`). `rs_image_from_bytes` has only these two callers, so a
  `vfs:` link decodes exactly like a downloaded image.
  - PNG over `https:` shows in the game: the travel icons from `orbiskate-assets`, `travel_location_travel.md` point 9.

## The path

`/sony_data` is a native mount of the real `/data/` (`rs_vfs_engine_mounts` `0x84e8e43`, `mods_vfs_mounts.md`). It
is mounted at boot, long before the music screen exists. A relative path would resolve under the in-memory `/data`, so
the link must start with `/`. A cover is therefore read at

`vfs:/sony_data/OrbiSkate/mods/<mod folder>/<file from reskate-music.json>`

## Plugin side

`src/features/music/mod_music.cpp` takes:

- each playlist's `"artwork"`;
- the root `"song_artwork"` (song id -> file).

A file is kept only if it passes ReSkate's `music_artwork_path` check (relative, no `..`, no `\ : % ? #`, ends in
`.png`) and its header is a PNG of at most 2048 x 2048 (ReSkate `png_ok`). `music_ui.c` passes the link as is in
playlist field 10.11 and song field 10.12. A song takes a mod cover only if it has no cover from the content cache
(as in ReSkate).

## Confidence

**probable**:

- The loader chain is read in the disassembly.
- Not tested on the console. In particular, a `vfs:` link from the music screen has never been tried.
- Whether the game caches these images, or how many it decodes at once, is unknown.
