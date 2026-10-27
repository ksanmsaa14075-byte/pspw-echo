# Freecam: local camera controller, FreeCamera transform, view pose (1.29)

Confidence: **`probable`** (IDA `eboot_129.i64`, 2026-10-24, never run on the console).
ReSkate: `Extension/Skater/client_camera_activation.h` `activate_free_camera`, `client_debug.cpp` `debug_flight_tick` /
`debug_restore_camera`, `source_spawn_camera.cpp` `source_camera_snapshot` / `debug_view_matrix`, `free_flight.h` `step_free_flight`;
addresses in `Build/20260929/client_source_spawn.h` (namespace `client_source_spawn`, aliased `spawn::`).

| item | IDA | offset (IDA - 0x400000) | first 16 bytes / value |
|---|---|---|---|
| `camera_mode_switch` (`rs_camera_mode_switch`) | `0x5fdaab0` | `0x5bdaab0` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` (+`48 4c 8b 3d`) |
| `camera_transform_setter` (`rs_free_camera_set_transform`) | `0x6152610` | `0x5d52610` | `c5 fc 10 06 c5 fc 10 4e 20 c5 fc 11 8f 90 01 00` |
| view manager `get_transform` (`rs_view_manager_get_transform`) | `0x5f62f70` | `0x5b62f70` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` (+`68 48 8b 05`) |
| camera controller vtable (PC `camera_controller_vtable`) | `0xbfdbc88` | `0xbbdbc88` | slot `+0xc0` = mode switch (PC `+0xb8`) |
| FreeCamera vtable (PC `free_camera_vtable`) | `0xbfefe90` | `0xbbefe90` | slot `+0xd8` = setter (PC `+0xd0`) |
| view manager pointer (PC `view_manager_registration`) | `qword_CC0D448` | `0xc80d448` | points to the static object `qword_CBEAF40` |
| view manager vtable | `0xbfd4d68` | `0xbbd4d68` | slot `+0x28` = get_transform |

Relocated vtable slots in `SCE_RELRO` hold module offsets in the IDA database (e.g. `[0xbfeff68] = 0x5d52610`); at runtime they are
`g_base + offset`, which is what the plugin compares.

## Proof

- **FreeCamera vtable.** Slot `+0xa0` (`0x61525f0`) returns `"FreeCamera"`, as PC slot `+0x98` (`0x142f8fcd0`, the only code reference to the
  inline `"FreeCamera"` after the PC vtable). Slot 0 is `lea rax, type; ret` on both. The Itanium ABI's two destructors shift every slot after the
  first by +8: PC `+0xd0` (setter) -> PS4 `+0xd8`. PS4 slots `+0xb0`/`+0xc0` set / clear `byte [+0x1b0]` and `byte [helper+0x52]` for helpers
  `[+0x1c0]`/`[+0x1c8]`, the PC activate / deactivate (`+0x1c0`, helpers `+0x1d0`/`+0x1d8`): FreeCamera fields after `+0x100` are 0x10 lower
  on PS4.
- **Setter.** Copies the 64-byte matrix to `cam+0x170..0x1af` (PC `+0x180`), then the base Camera transform (PC tail call `0x141707a10`) is
  inlined: finite check, then the matrix to `+0x10` and `+0x50` (16 floats each, PC same) and zero at `+0x90`. `+0x50` is the matrix
  ReSkate's `debug_view_matrix` reads.
- **FOV.** FreeCamera ctor `rs_free_camera_ctor` (`0x614b900`) stores the vtable and `mov dword [rbx+0ACh], 425C0000h` (55.0): FOV at
  `+0xac`, as PC `camera_fov_init` (`0x142f8bcb5 mov [rbx+0xac], 0x425c0000`).
- **Controller.** `rs_camera_controller_ctor` (`0x5fd9310`) stores vtable `0xbfdbc88`, `u32 [+0x118]` = local id, and calls
  `0x5fd9520`, which creates the FreeCamera, stores it at `[+0xc8]` (`a1+200`) and the selector at `[+0xc0]`, then calls the camera's
  `vtable+0xd8` (the setter) with the pose from `qword_CC0D448->vtable+0x28` - the same sequence as PC `0x142f273f0`.
- **Mode switch.** Slot `+0xc0` of the controller vtable (`0x5fdaab0`): `if ([rdi+8] != mode) { if (mode <= 1 && !byte[rdi+mode+0xd8]) {
  view_manager->get_transform(&m, [rdi+0x118], 0); camera->set_transform(&m); byte[rdi+mode+0xd8] = 1; byte[rdi+0xe0] = 0; }
  this->vt[0xd8](old); this->vt[0xd0](mode); [rdi+8] = mode; }` - PC `0x142f2c360` with its two calls inlined.
- **Controller from the player manager.** `0x5f8e3c4`: `mov rax,[rbx+0A8h]` (a game context, by the next line); `mov ecx, dword_CC11A40`; `mov rax,[rax+rcx]`
  (local player manager, `multiplayer_local_player.md`); `mov rdi,[rax+710h]`; `call [vtable+0C8h]`: manager `+0x710` = camera controller,
  same offset as PC `source_camera_snapshot` (`id.manager + 0x710`).
- **View pose.** `rs_view_manager_get_transform(vm, out[16], local_id, 0)` walks the views, finds the one of `local_id` and copies the
  selected camera's `+0x50..+0x8f` to `out` (or asks a fallback camera). `qword_CC0D448` is set in `0x5f66a00` to the static object
  `qword_CBEAF40`, whose vtable is `off_BFD4D68`.

## Not ported / differences

- ReSkate's identity checks (TLS block, selector tree, view collection, input helpers, `view_enabled`) are not reproduced: the plugin checks
  the code bytes, the controller and FreeCamera vtables, the vtable slots it calls, and `mode == 0` before taking the camera.
- Teleport to Freecam (`tp_to_freecam`) uses the TeleportManager call of `skater_teleport.md`.
- REPLAY EDITOR keyframe smoothing (`Extension/ReplayKeyframes/`) is a separate feature, not ported.
- The PS4 noclip keeps its own fly speed (PC shares the Freecam speed).
- IDA has no function defined at `0x6152610` (only the label `rs_free_camera_set_transform`, reached through the FreeCamera vtable);
  the bytes and the vtable slot were checked, no local re-analysis was done.
- ReSkate's "native camera update phase" gate is not reproduced: the plugin calls the camera from the client tick hook, after the
  game's own client update (`client_update_hook` calls the original first), which is where ReSkate's comment places its flight tick.
- Look input: the right stick in rad/s (yaw 2.5, pitch 2.0) instead of ReSkate's per-frame `25 * 0.0025`; stick down looks down, as
  ReSkate's `look_y = -XInput ry` (the PS4 stick y grows downwards). Deadzone per axis (240 / 1000) instead of radial.
- Config switch `freecam` (default 1): no hook or patch, the camera is only taken after the menu toggle.
