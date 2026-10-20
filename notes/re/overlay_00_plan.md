# Overlay without the official SDK (ImGui)

Goal: draw Dear ImGui over the game with OpenOrbis only (the repo is public, no Sony headers or libraries).
Ex's renderer used the Gnm/Gnmx helper classes of the official SDK; those are the part to replace.

## Stage 1 (this commit): probe, `overlay_probe`
- Hook the GOT slot behind the game's `sceVideoOutRegisterBuffers` import stub (`0xa040710`, `ff 25 a2 6c e0 01`, IDA 2026-10-21):
  logs handle, buffer addresses, attribute (format, tmode, size, pitch).
- Thread: second event queue on the video-out flip event of that handle; after each flip, `sceVideoOutGetFlipStatus.currentBuffer` is the
  displayed buffer, which the GPU no longer writes. It gets a 64x64 red square drawn by the CPU assuming a linear layout.
- Read the log: `tmode` 0 = tiled, 1 = linear (to confirm). Linear and visible square: a software rasterizer for ImGui draw lists is enough.
  Tiled: the square shows up as scattered dots and the tiling (display 2D thin) must be implemented, or the GPU path used.

## Stage 1b: tiling with opengnm (MIT)
- https://github.com/PS4-OpenGNM/opengnm, pinned at `4b295ca` by `scripts/ci/setup-toolchain.sh` (tools/opengnm). Only `src/gpuaddr/*`,
  `dataformat.c` and `error.c` are built into the plugin (self-contained: libc only). The Gnm driver part is not used.
- `sceGpaComputeSurfaceCoord` gives the byte offset of a pixel for a tile mode, so the CPU can draw into a tiled display buffer.
- The attribute only says tiled/linear. `detect_tiling` (flip #120) tries display linear-aligned, 1d-thin and 2d-thin on GPU base and Neo and
  logs the mean neighbour difference in two 96x96 blocks: the right layout gives a small number, a wrong one a large one. The best one is
  used for the marker. Risk: opengnm calls `abort()` on a mode it rejects, which would crash the game.
- GPCS4 (https://github.com/Inori/GPCS4) is an emulator: useful as a reading reference for PM4/shaders only (GPL, not linked).
- A GPU path (own command buffer appended to the game's submit, ImGui shaders) stays possible later with opengnm's DrawCommandBuffer.

## Next, depending on the result
1. Linear or tiling understood: CPU rasterizer of `ImDrawData` (triangles with texture atlas, alpha blend) in the displayed buffer.
2. Input: `scePadReadState` (OpenOrbis `orbis/Pad.h`), menu toggled by a combo, game input masked while open.
3. Menu: create session (online), pairing code, travel destinations, noclip.
Confidence: `à vérifier` (nothing tested on console).

## What Ex's debug UI work found (1.29 and 1.25 console runs, 2026-10-16/17)
- The game presents through `sceGnmSubmitAndFlipCommandBuffersForWorkload` of `Engine.Render.Core2.PlatformPs4.prx` (stub +0xA48), not through
  the eboot's Submit imports (idle). The video-out handle is opaque (`0x4e100200`), `GetRes` works with it, plain `0..255` handles do not.
- Display slots 0-2 are taken by the game: a 4th buffer gets `NO_EMPTY_SLOT`, `UnregisterBuffers` on the live set stalls the present.
  An extra DCB spliced into ForWorkload crashed the game. A CPU paint into a *scraped* render target closed the game: wrong object.
- Consequence for the CPU overlay (this plan): hook only `sceVideoOutRegisterBuffers` through the eboot GOT slot at plugin load
  (it fires once at boot, +2.8 s in run of 2026-10-21, before anything else), use the registered addresses, never register, unregister
  or submit anything. The pad stubs below were re-checked in IDA 2026-10-21 (`ff 25` stubs, GOT slots match):
  `scePadReadState` 0xA03FEE0 (GOT 0xBE46FA0), `scePadRead` 0xA03FF00 (GOT 0xBE46FB0).
- Pad design from Ex (BO2 parity): hook `scePadRead` (primary) and `scePadReadState`, L1+R1 edge with ~350 ms debounce, copy the state for ImGui,
  return a zeroed pad to the game while the menu is open and ~350 ms after it closes.
