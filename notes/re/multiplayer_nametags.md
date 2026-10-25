# Nametags: the local view's camera (matrix, FOV) (1.29)

Confidence: **`probable`** (IDA `eboot_129.i64`, 2026-10-24, never run on the console).
ReSkate: `Extension/UI/Overlay/nametag_overlay.cpp` (`draw_nametags`: projection, style), `Extension/Multiplayer/Hud/custom_nametags.cpp`
(`read_live_view`: camera `+0x50` matrix, `+0xac` FOV), `Extension/Skater/source_spawn_camera.cpp` (`source_camera_snapshot`: views
`[view_manager+8 .. +0x10]`, the one whose `+0x148`/`+0x14c` are 0, active camera `[view+0x2b0]`, FOV `camera+0xac`).
Addresses `spawn::view_manager*` (`Build/20260929/client_source_spawn.h`), `engine::camera_vtable` (`engine.h`).

## Native or overlay

ReSkate does **not** use the game's native nametags any more: `Session/session_commands.cpp` calls `set_native_nametags_enabled(false)`
and `set_custom_nametags_enabled(...)`, i.e. its nametags are the overlay ones (`custom_nametags` + `nametag_overlay.cpp`). The native
path (`native_indicators.cpp`: presenter/widget hooks, model manager, reflected-type checks, ~20 addresses) is dead code there, so it was
not ported. OrbiSkate keeps the overlay path, fixed to ReSkate's behaviour.

## What the plugin reads (no hook, no patch, no game function called)

From the client tick:
- the view matrix with `rs_view_pose` (`freecam.c`: `rs_view_manager_get_transform`, see `skater_freecam.md`);
- the FOV with `rs_view_fov`, which redoes in C what the game's own getter `rs_view_get_fov` computes.

| item | IDA | offset (IDA - 0x400000) | notes |
|---|---|---|---|
| `rs_view_get_fov` (view vtable `+0x60`) | `0x5f6ccb0` | `0x5b6ccb0` | 16 bytes `55 48 89 e5 53 50 48 8b 07 48 89 fb ff 90 00 01` (32 checked, `ADDR_VIEW_GET_FOV_BYTES`) |
| `rs_view_vtable` | `0xbfd4fb8` | `0xbbd4fb8` | slot `+0x60` = `0x5b6ccb0` (checked) |
| `rs_view_ctor` | `0x5f6a4c0` | `0x5b6a4c0` | not used, proof only |
| `rs_view_get_camera` (view vtable `+0x100`) | `0x5f6cbe0` | | `mov rax,[rdi+2B0h]; ret` |
| `rs_view_manager_get_fov` (view manager vtable `+0x38`) | `0x5f66990` | | proof only |
| `rs_view_manager_find_view` (view manager vtable `+0x90`) | `0x5f66c50` | | proof only |

Fields (`addr.h`, block "Nametags"): views = pointers from `[vm+0x08]` to `[vm+0x10]`; view `+0x148` u32 local id, `+0x14c` u32 kind,
`+0x15c` float FOV factor, `+0x2b0` active camera, `+0x328` camera settings (float current FOV at `+0x6c`); camera `+0xac` FOV (degrees).

## Proof

- `rs_view_get_fov` (`0x5f6ccb0`): `call [rax+100h]` (= `rs_view_get_camera`, `[view+0x2b0]`); if non-null, `vmovss xmm0,[rax+0ACh]`,
  `vucomiss xmm0, 1e-6` (`dword_A685984`), `ja` keeps it; else `mov rax,[rbx+328h]` / `vmovss xmm0,[rax+6Ch]`; then
  `vmulss xmm0, xmm0, [rbx+15Ch]`. The sibling `0x5f6cbf0` (slot `+0x58`) uses the same choice and copies it to the settings' `+0x70`.
- `rs_view_manager_get_fov` (`0x5f66990`): `call [rax+90h]` (find the view for (local id, kind)), then `jmp [rcx+60h]` on the view;
  1.0 when none. `rs_view_manager_find_view` walks `[vm+8 .. vm+0x10]` comparing vfunc `+0xb8` (`mov eax,[rdi+148h]`) and `+0xb0`
  (`mov eax,[rdi+14Ch]`).
- `rs_view_ctor` (`0x5f6a4c0`, called with `(view, vm, local id, 0)` by the view manager's `0x5f627f0`, which pushes the 0x490-byte object
  into `vm+8`): stores `rs_view_vtable`, `+0x148 = local id`, `+0x14c = kind`, `+0x2b0 = 0`, `+0x15c = 1.0`. Same layout as the PC view
  (`+0x148`/`+0x14c`/`+0x2b0`, ReSkate `source_camera_snapshot`).
- View manager slot `+0x10` (`0x5f62ef0`, override): writes a matrix at `view+0x170` and `fov * 0.0174533` at `+0x1b0` (radians, flag
  `+0x1b4`): not read by the plugin.
- Why the previous walk failed on the console (log `nametags: view camera FOV unknown, using 55 degrees`, no `view camera ...` line):
  the matching record of `[vm+0x28]` had no camera pointer (it is driven by another source), so `+0xac` was never read.

## Behaviour (as ReSkate) and differences

- Anchor: received root + 1.0 m up (ReSkate `session.cpp`: `tag.head = render_pose.root.position; tag.head[1] += 1.0f`). The head
  bone was not used: the received bones are parent-relative, ReSkate does not use them either.
- Shown up to 120 m (`name_distance`). Past it, or off screen: nothing (ReSkate draws a dot / an edge dot: not ported).
- No FOV: nothing drawn (ReSkate `nametags_pending`), log `nametags: view FOV unknown, nametags hidden`.
- Style: name in the menu's bold font, distance in grey, on an opaque rounded dark pill (the overlay writes pixels without reading the
  screen, so ReSkate's shadowed text on the picture cannot be reproduced; no translucency).
- Distance from the camera (ReSkate: from the local skater). Hidden only while the plugin menu is open (ReSkate also follows the game's
  `DelMar_UI_ScreenData` menu/hide flags: not ported). Chat bubbles (40 m) over a speaker's head: not ported; the chat is a corner
  panel instead (`notes/re/overlay_02_chat.md`).
- The FOV is taken as vertical (as ReSkate).
