# Replay video export: recording the screen ourselves

Confidence: **`validated on host`** (encoder and AVI writer), **`à vérifier`** on the console (grab speed, frame rate).
No new game address: nothing here reads the game, it only reads the display buffer the overlay already knows.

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

## Open on the console

- Grab cost: 1920x1080 read as 8x8 tiles, ~2 M uncached 32-bit loads per frame (contiguous path: 518 k 16-byte loads). Logged
  per capture ("grab avg ... ms"); if it holds the flip thread over 33 ms, next steps are 720x405 output, half-rate capture
  (grab every other flip, AVI rate 15), or moving the grab to the encoder thread.
- JPEG encode cost on Jaguar (host: ~1-2 ms for 960x540): logged ("encode avg ... ms").
- Whether the tile `memcpy` is contiguous in the console's real `2d-thin` layout (expected; the per-pixel fallback works otherwise).
