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

## Next, depending on the result
1. Linear or tiling understood: CPU rasterizer of `ImDrawData` (triangles with texture atlas, alpha blend) in the displayed buffer.
2. Input: `scePadReadState` (OpenOrbis `orbis/Pad.h`), menu toggled by a combo, game input masked while open.
3. Menu: create session (online), pairing code, travel destinations, noclip.
Confidence: `à vérifier` (nothing tested on console).
