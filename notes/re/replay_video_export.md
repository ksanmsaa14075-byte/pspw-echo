# Replay video export: recording the screen ourselves

Confidence: **`validated on host`** (encoder and AVI writer), **`à vérifier`** on the console (grab speed, frame rate).
The recorder itself reads no game address (only the display buffer the overlay already knows). The investigation added
to it (`trace_export`, "Following the native export at the file level") does hook game import stubs, each with its bytes
and proof.

## Why not the game's or the platform's encoder

The game's replay export asks for a platform video capture: the PS4 UI answers "La capture vidéo native n'est pas disponible sur
cette plateforme / Tu dois utiliser un outil d'enregistrement de ton choix". ReSkate's own capture path
(`reference/ReSkate/Extension/Rendering/Capture/`, `20260929/replay_export.h`) hands that to the same platform recorder, and
libSceVideoRecording / libSceJpegEnc are not in the OpenOrbis toolchain (no stub, no NID to call). The game's MovieEncoder
(`0x...`, see `replay_drafts.md`) only consumes the natives it is given.

So the plugin records what the console shows: the overlay's flip thread has the displayed buffer and its tiling layout, and the
panel code already proved the CPU can read it. No GPU work, no game memory, no game function.

## Format: Motion JPEG in AVI

- One baseline JPEG per frame (JFIF, 4:2:0, quality 75), 960x540: half of the 1920x1080 display, a 2x2 box average.
  Chosen after measuring the encoder cost (below): the full 1080p frame is 4x the pixels and the AVI would be ~1 MB/s.
- AVI (`RIFF`/`AVI `, `LIST hdrl` + `LIST movi` + `idx1`), one `MJPG` stream, no audio, the layout ffmpeg's muxer writes.
  `dwRate`/`dwScale` are patched at stop from the wall time the capture took, so the file plays at the speed it was recorded even
  when the console drops frames; `dwMicroSecPerFrame` and the frame counts are patched too.
- Output: `/data/OrbiSkate/replays/replay-<uptime ms>.avi`. It is a plain AVI: VLC, ffmpeg, the PS4's own media player and Windows
  read it. `ffmpeg -f null -` and `ffprobe` were run on host-made files (index offsets, sizes, rate, seek).

## Grab (`overlay_grab_frame`, features/overlay/overlay.c)

- Input: `g_buffers[currentBuffer]` right after the flip event, before this flip's overlay drawing. The buffer is being scanned out,
  the GPU no longer writes it.
- Layout: the same `g_layout`/`pixel_offset`/`g_intra` the nametags use. An 8x8 display tile holds a 4x4 block of output pixels
  (8 and 2 both divide the tile), so one `sceGpaComputeSurfaceCoord` per tile instead of per pixel: 240x135 = 32 400 tile
  base offsets, computed once per layout (147 KB of BSS).
- Inside a tile: the 64 intra-tile offsets are uniform (checked by `tag_tiles` on five tiles). When they are 64 distinct
  four-byte slots covering the 256 bytes, one `memcpy` of the whole tile is enough (`g_grab_slot` permutation); otherwise the 64
  pixels are read one by one. The log line says which path is used ("contiguous" or not).
- 10-bit `A2R10G10B10` (`0x88000000`) and 8-bit `A8R8G8B8` are handled: sum the 2x2 box per channel, `>> 4` (10-bit) or `>> 2`
  (8-bit), write BGRA8 with alpha 255.
- BSS only, never the game heap: 2 frame slots 960x540x4 (4.15 MB), JPEG buffer (1.6 MB), tile bases (147 KB), AVI frame sizes
  (64 KB).

## Threads

- Grab: the overlay flip thread, into one of two frame slots. Both busy: the frame is dropped (counted), never queued.
- Encode: its own thread (`orbiskate_video`), JPEG + `avi_add_frame`, 1 ms poll. Hand-off by slot state (IDLE / FILLING / READY /
  BUSY) with atomics and a session number so a frame grabbed around a stop can never land in the next file.
- Start/stop: SETTINGS > SCREEN > "Record the screen" (no new pad chord). Stop waits up to 3 s for the encoder, patches the rate and
  closes the file; if the encoder is stuck the file is left alone rather than closed under it.

## Host validation (2026-10-25)

- Grab: the function text taken verbatim from `overlay.c` and run against a synthetic 32bpp 8x8-tile surface (240x135 tiles,
  interleaved tile order), with a gradient + checkerboard image: 0 wrong pixels out of 518 400 against a reference 2x2 box
  average, in all four paths (contiguous tile `memcpy` / per-pixel reads x `A2R10G10B10` / `A8R8G8B8`). A shuffled intra-tile
  permutation (valid, not contiguous) also matches, which is the fallback the console would take if its tiles are not linear.
- Encoder (`jpeg_encoder.c`, tables from Go's `image/jpeg`, BSD-3): on a smooth 960x540 image, PSNR 38.13 dB at q70 (PIL 38.37),
  39.21 dB at 1920x1080, 27.26 dB at 63x17; every file decodes clean in ffmpeg and PIL; DQT/DHT/SOF/SOS byte-identical to PIL's.
- Quantization must round to nearest (`(b*recip + 32768) >> 16`, libjpeg's `DIV`): truncation put a -1 grid in every block,
  PSNR 16 dB and 10x the bytes. That was the bug of the first host run.
- AVI (`avi_writer.c`): 30 frames at 30/1 = 1.0 s; `ffprobe` sees 30 frames, 30/1; `ffmpeg -f null -` clean; `-ss` seek works;
  `idx1` offsets point at the `00dc` fourccs; RIFF/movi sizes exact; rate patch 30 frames/1500 ms -> 20/1; no-index mode
  (`flags 0`, no `idx1`) still plays; odd frame sizes are padded.

## Following the native export at the file level (`trace_export=1`)

The catalogue entry is created (and removed) by the game's own export, so the export is real; what is not known is whether
it ever writes a video locally, and where. Guessing from the decompiled catalogue code is not enough (the write goes
through the engine VFS, then a platform service). Instead the plugin watches the file calls the game itself makes:
`src/features/replay/export_trace.c` hooks the game's import stubs for `sceKernelOpen/Close/Write/Unlink/Rename` and
`fopen/fwrite/fclose` at their GOT slots (`hook_got_import`, the same mechanism as `vo_register_buffers_plt`). Every hook
forwards to the original; none logs, allocates or calls anything else (a game thread could be inside the loader).

| Role | IDA EA | `addr.h` name | `ADDR_SITES` offset | First 6 bytes |
|---|---|---|---|---|
| `sceKernelOpen` | `0xa440d10` | `media_io_open_plt` | `0xa040d10` | `ff 25 a2 69 e0 01` |
| `sceKernelClose` | `0xa440e10` | `media_io_close_plt` | `0xa040e10` | `ff 25 22 69 e0 01` |
| `sceKernelWrite` | `0xa4411f0` | `media_io_write_plt` | `0xa0411f0` | `ff 25 32 67 e0 01` |
| `sceKernelUnlink` | `0xa4411e0` | `media_io_unlink_plt` | `0xa0411e0` | `ff 25 3a 67 e0 01` |
| `sceKernelRename` | `0xa441250` | `media_io_rename_plt` | `0xa041250` | `ff 25 02 67 e0 01` |
| `fopen` | `0xa440c50` | `media_io_fopen_plt` | `0xa040c50` | `ff 25 02 6a e0 01` |
| `fwrite` | `0xa440b00` | `media_io_fwrite_plt` | `0xa040b00` | `ff 25 aa 6a e0 01` |
| `fclose` | `0xa440900` | `media_io_fclose_plt` | `0xa040900` | `ff 25 aa 6b e0 01` |

Bytes read from `1.29/eboot.bin` on 2026-10-25 (file offset = IDA EA − `0x3fc000`); the control is
`vo_register_buffers_plt` (`0xa040710`, `ff 25 a2 6c e0 01`), already proven on the console. `patch.c` verifies these
six bytes before patching, so a wrong address only logs a MISMATCH.

The hooks never touch the plugin's own log: `rs_log` opens the file through the **plugin's** GOT, not the game's, so a
hook on the game's `sceKernelOpen` cannot recurse into it. The hooks write into a lock-free ring (256 events, a per-slot
sequence number, no locks and no allocation); the client tick drains it and prints. Only fds whose **write-mode** open
was seen (`O_WRONLY`/`O_RDWR`/`O_CREAT`/`O_TRUNC`) get their writes and close recorded — the lock-free 64-entry table
keeps streaming reads from flooding the ring — while read-only opens are printed only when the path looks like media or
catalogue content (`video`, `movie`, `captur`, `export`, `catalog`, `manifest`, `replay`, `.mp4`, `.jpg`, …). Same for
`fopen`/`fwrite`/`fclose` on the stdio side. The output stops at 400 lines per session so a stuck loop cannot fill the card.

What a run should show, in the log (`grep -a trace_export /data/OrbiSkate/orbiskate.log`):

- `open '<path>' flags 0x31 -> 7` — a write-mode open (`0x201` = create+write, `0x601` = create+truncate+write); `FAILED`
  appended when the call returned a negative fd. The `-1` line is as interesting as a success.
- `write fd 7: 65536 bytes` / `close fd 7 after 1234567 bytes in 19 writes to '<path>'` — this is the file the export
  actually produced, and its size.
- `unlink '<path>' -> 0` / `rename 'a' -> 'b' = 0` — where a finished file is moved, or the local copy deleted after the
  upload (the catalogue entry disappears about 72 s after it appears).
- `fopen '<path>' mode 'wb' -> 0x…` and `fclose FILE* 0x… after N bytes in M writes` — the same for the movie encoder
  if it uses stdio rather than the VFS.

`trace_export=0` in `/data/OrbiSkate/config.ini` turns the whole module off; the hooks stay installed (observe-only) and
the ring is simply not printed.

### The capture component behind the export (static map, 2026-10-25)

All addresses from `tools/ida/eboot_129.i64` (offset = EA − `0x400000`); prologues re-read from `1.29/eboot.bin` and
checked by `patch.c` before anything is written.

| Role | IDA EA | `addr.h` | Evidence |
|---|---|---|---|
| capture service constructor | `0x1F22450` | — | called from `0x547FAE`; allocates 168 bytes (`sub_16D5520`), stores vtable `off_BD87730`, calls the error map `sub_20D43D0`, publishes `qword_CA28E38`. Unconditional: the service object exists on every platform. |
| service singleton | `0xCA28E38` | `ADDR_DINGO_CAPTURE_SERVICE` `0xc628e38` | read by `sub_1FAD420` (duration/settings, `+124/+128/+0x90`), `sub_1FAC340` (stop/teardown, reports `0x88880003`), `sub_1FAF60`, `sub_3056AA0`, `sub_36F1E60`. |
| video start | `0x1FAB4C0` | `dingo_capture_start` `0x1bab4c0` | builds `"video-"` + `"webm"` (`sub_1FA9910`) under `/temp_saved_content`, sets up a `"GameCapture"` job (`sub_69D9D50`, resolution tables `qword_A564D38/50`, bitrate `qword_A564D68`); its **only** xref is `sub_3056950+0x31`. Prologue (20 B): `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec 58 01 00 00`. |
| screenshot + draft save | `0x1FAB180` | — | calls `sub_1FAA210`; uses `/temp_saved_content`; **only** xref is `sub_30568F0+0x31`. This is the path the console run actually exercised. |
| screenshot | `0x1FAA210` | `dingo_screenshot` `0x1baa210` | builds `"screenshot-"`; **only** xref is `sub_1FAB180+0x286`; decompiled prototype takes its argument in `xmm0` (`double a1`). Same 20-byte prologue. |
| RPC thunks | `0x30568F0`, `0x3056950` | — | one `call` each into the two methods above; both reached from the component wiring `sub_1FAAAA0` (methods installed at `+24/+32/+40/+48/+56`). Outside these thunks nothing calls the capture methods. |
| error map | `0x20D43D0` | — | `0x88880001` OK, `0x88880002` "Feature available on platform", `0x88880003` "Another capture in progress", `0x88880004` "Video capture not started", `0x88880005` "User not logged in", `0x88880006` "only available in replay (FB movie encoder)", `0x88880007` "encoder not in correct state", `0x88880008` "Capture prohibited", plus `0x95fd13ba`, `0xb87f89eb`, `0x8a55eb50`. |

Negative evidence (why the presence of an encoder is not proof it is used): the `MovieEncodingCapture` job builder
`sub_6A03990` has **no xrefs**, and the `MovieEncoderId_*`, `MovieEncoderContainer_*`, `MovieEncoderVideoCodec_*` and
`FirstPartyScreenRecorderStatus_*` strings have **no code or data xrefs** — they are enum-name registries. The eboot does
ship libvpx 1.7.0 (`WebM Project VP8 Encoder v1.7.0` at `0xa8b73a7`, `VP9 Encoder v1.7.0` at `0xa8b63d0`, `V_VP8` at
`0xa6b94db/0xa6b9765`, `VP80` at `0x69a5642`), next to its decoders, so an offline VP8/VP9 encode is possible in the
engine; the strings alone do not say who calls it.

### Probing the two entry points (`trace_export=1`, 2026-10-25)

`hook_export_trace` also installs `install_logging_hook` on `dingo_capture_start` and `dingo_screenshot`, so the next
export run shows whether the native path reaches the component at all:

- The hook is jumped into at the function's first byte, so a normal C wrapper would clobber the registers the function is
  about to read (the screenshot's argument is in `xmm0`, and the start thunk fills `xmm0` before calling). The naked entry
  saves `rdi/rsi/rdx/rcx/r8-r11` and `xmm0-7`, calls `tr_note_call(kind, a1, a2, a3, sp)`, restores everything and
  `jmp`s to the Detour stub. Nine pushes keep `rsp` 16-byte aligned, and the pops put it back exactly where the game
  function expects it, so its stack frame, return value and `[rsp]` are untouched.
- The event carries the first three arguments and the first six game-code pointers found above the return address (one
  `sceKernelQueryMemoryProtection` for the page, at most 96 qwords): that is the call chain inside the replay editor.
- At load the log prints the service slot: `trace_export: dingo capture service 0x…` (or `(not created)`).
- Expected lines during an export: `dingo screenshot a1=… a2=… a3=…` + `back 0x… 0x…`, and the same for
  `dingo capture start`. The screenshot line is the control: the file trace proved that path runs. If the start line is
  missing, the editor refuses before asking for video (then walk the `back` addresses of the screenshot / catalogue mkdir
  to find the gate, and check the error-map codes above). If it is present, the failure is inside the encoder and `a2`
  is the settings block to decode.

## Open on the console

- Grab cost: 1920x1080 read as 8x8 tiles, ~2 M uncached 32-bit loads per frame (contiguous path: 518 k 16-byte loads). Logged
  per capture ("grab avg ... ms"); if it holds the flip thread over 33 ms, next steps are 720x405 output, half-rate capture
  (grab every other flip, AVI rate 15), or moving the grab to the encoder thread.
- JPEG encode cost on Jaguar (host: ~1-2 ms for 960x540): logged ("encode avg ... ms").
- Whether the tile `memcpy` is contiguous in the console's real `2d-thin` layout (expected; the per-pixel fallback works otherwise).
