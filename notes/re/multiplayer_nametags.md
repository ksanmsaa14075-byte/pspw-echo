# Nametags: the local view's camera (matrix, FOV) (1.29)

Confidence: **`probable`** (IDA `eboot_129.i64`, 2026-10-24, never run on the console).
ReSkate: `Extension/UI/Overlay/nametag_overlay.cpp` (`draw_nametags`: projection), `Extension/Multiplayer/Hud/custom_nametags.cpp`
(`read_live_view`: camera `+0x50` matrix, `+0xac` FOV), `Extension/Skater/source_spawn_camera.cpp` (`source_camera_snapshot`: the active
camera `[view+0x2b0]` of the view whose `+0x148`/`+0x14c` are 0; `publish_local_camera_view`). Addresses `addr::engine::camera_vtable`
(`Build/20260929/engine.h`), `spawn::view_manager*` (`client_source_spawn.h`).

No hook, no patch, no new function called. The plugin reads, from the client tick:

- the view matrix with `rs_view_pose` (`freecam.c`: `rs_view_manager_get_transform`, already in `skater_freecam.md`);
- the FOV of the camera that matrix comes from, by walking the same records as `rs_view_manager_get_transform` (`rs_view_fov`).

| item | IDA | offset (IDA - 0x400000) | value |
|---|---|---|---|
| base Camera vtable (`rs_camera_vtable`, PC `engine::camera_vtable`) | `0xbfefae8` | `0xbbefae8` | slot `+0xa0` = `0x61494d0` (`lea rax, "Camera"; ret`) |
| view manager pointer / vtable / get_transform | see `skater_freecam.md` | `0xc80d448` / `0xbbd4d68` / `0x5b62f70` | 32 bytes checked by `freecam.c` |

Fields (`addr.h`, block "Nametags"): `[view manager +0x28]` = views object (mutex at `+0x30`); records of `0x1b0` bytes from `[views+0x08]`
to `[views+0x10]`; record `+0x00` camera, `+0x08` other source (its local id at `+0x50`), u32 `+0x34` kind; camera `+0xa8` u32 local id,
`+0x50` 4x4 matrix (rows right, up, back, position), `+0xac` float FOV in degrees.

## Proof

- `rs_view_manager_get_transform` (`0x5f62f70`, 16 bytes `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec`):
  `mov rax,[rdi+28h]` / `lea r14,[rax+30h]` (mutex, `sub_50E2610` trylock loop, `scePthreadMutexUnlock(r14)` on every exit);
  `mov rax,[rbx+8]` / `mov rcx,[rbx+10h]` / `add rax,1B0h` (the walk); `mov rdx,[rax+8]` then `[rdx+50h]` compared to the local id, else
  `mov rsi,[rax]` then `[rsi+0A8h]` compared, else 255; `cmp [rax+34h], r15d` (4th argument, 0 for the local view); then
  `vmovups ymm0/1, [rsi+50h]/[rsi+70h]` copies the camera's matrix to the output. `rs_view_fov` reproduces this match and reads `+0xac`
  of the same camera.
- Camera layout: `rs_free_camera_ctor` (`0x614b900`) inlines the base Camera constructor: stores `rs_camera_vtable`, the identity at
  `+0x10`/`+0x50`, `*(u32*)(a1+168) = local id` (`+0xa8`, 255 = `dword_C9FF148`), `vmovups [rbx+0ACh]` (FOV slot, 0.0 for a base
  Camera), then the FreeCamera vtable and `55.0` at `+0xac` (`skater_freecam.md`). PC reads `+0xac` on both camera types
  (`publish_local_camera_view`, `read_live_view`).
- `rs_camera_vtable` slot `+0xa0` returns `"Camera"` (`0xa68abe0`), as the FreeCamera's `+0xa0` returns `"FreeCamera"`.

## Not ported / differences / uncertainties

- PC finds the camera through the view collection (`[view+0x2b0]`); the PS4 walk is the one of `rs_view_manager_get_transform`, whose
  records differ from the PC views (0x1b0 bytes, camera pointer first). Read without the views' mutex (the game thread is the one that
  changes them, but this is not proven).
- **FOV of the player camera not verified**: the base Camera ctor leaves `+0xac` at 0; something sets it later for the player camera.
  If the value is outside 1..175 the plugin uses 55 degrees and logs `nametags: view camera FOV unknown`. The log line
  `view camera ... vtable +0x... (Camera|FreeCamera|other), fov ...` tells which camera and FOV were found. The FOV is taken as vertical
  (as ReSkate); a 16:9 picture is assumed.
- Head point = received root + 2.1 m up (ReSkate uses the head bone). Distance from the camera (ReSkate: from the local skater).
- Drawn by the CPU into the displayed buffer after each flip, menu closed only, not on the GPU overlay path (`gpu_overlay=1`).
