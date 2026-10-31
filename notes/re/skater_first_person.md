# Skater: first person camera (1.29)

Confidence: **`probable`** (IDA `eboot_129.i64`, 2026-10-24, never run on the console).
ReSkate: `Extension/Skater/client_first_person.cpp` (`first_person_head_matrix`, `first_person_hide_head`), `client_debug.cpp`
(`debug_flight_tick`, `debug_restore_camera`), `client_camera_activation.h` (`activate_free_camera`), `Engine/Game/Skater/first_person_spring.h`
(stabilize, target); UI `Extension/UI/Overlay/skate_menu_skater.cpp` (`first_person_controls`).

No hook and no patch of its own. It calls two game functions, from the client tick (game thread), and writes one float and the
head-joint scale of the local skater's pose.

## Addresses

The camera addresses are the ones of `skater_freecam.md` (same proof, re-read for this note). The `#define`s are the freecam block's; first person adds
the two functions to `ADDR_SITES` (32 bytes) to check them with `checked_function`.

| item | IDA | offset (IDA - 0x400000) | first 16 bytes / value |
|---|---|---|---|
| `camera_mode_switch` (`rs_camera_mode_switch`) | `0x5fdaab0` | `0x5bdaab0` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` |
| `free_camera_set_transform` (no function in the database) | `0x6152610` | `0x5d52610` | `c5 fc 10 06 c5 fc 10 4e 20 c5 fc 11 8f 90 01 00` |
| camera controller vtable (`rs_camera_controller_vtable`) | `0xbfdbc88` | `0xbbdbc88` | `[+0xc0]` = `0x5bdaab0` (module offset, relocated) |
| FreeCamera vtable (`rs_free_camera_vtable`) | `0xbfefe90` | `0xbbefe90` | `[+0xd8]` = `0x5d52610` (module offset, relocated) |

32 bytes as in `ADDR_SITES` (read 2026-10-24):
- `camera_mode_switch`: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 48 4c 8b 3d 68 af 26 06 49 8b 07 48 89 45 d0 8b`
- `free_camera_set_transform`: `c5 fc 10 06 c5 fc 10 4e 20 c5 fc 11 8f 90 01 00 00 c5 fc 11 87 70 01 00 00 8b 4e 08 8b 46 10 c5`

Fields: local player manager (`multiplayer_local_player.md`) `+0x710` = camera controller; controller `+0x08` u32 mode (0 player
camera, 1 FreeCamera), `+0xc8` FreeCamera; FreeCamera `+0xac` float FOV in degrees.

## Proof (short, details in `skater_freecam.md`)

- Mode switch decompile: `if (a1[2] != mode) { if (mode <= 1 && !byte[a1+mode+0xd8]) { view_manager->vt[0x28](&m, a1[70], 0);
  [a1+0xc8]->vt[0xd8](&m); ... } vt[0xd8](old); vt[0xd0](mode); a1[2] = mode; }`: same as PC `camera_mode_switch` (`0x142f2c360`).
  The controller vtable slot `+0xc0` points to it; `+0xc8` (`a1+200`) is the camera it hands the view pose to.
- Setter: copies the 64-byte matrix (rows right, up, backward, position) to `cam+0x170`, then the base camera's `+0x10` / `+0x50`, as
  PC `camera_transform_setter` with its tail call inlined. FreeCamera vtable slot `+0xd8` points to it.
- FOV `+0xac`: FreeCamera ctor stores `55.0` there, as PC `camera_fov_init`.
- `[manager+0x710]` = controller: `0x5f8e3c4` (`mov rdi,[rax+710h]` after the player manager load), as PC `source_camera_snapshot`.

The plugin checks the 32 code bytes of both functions and that the two vtable slots point to them (`functions()` in `first_person.c`),
and the controller and FreeCamera vtables before every use; any mismatch turns first person off with a log line.

## Head pose

From the skater animation hook (`multiplayer_skater_anim_update.md`, installed by `mp_probe=1`), after the original:

- local skater = component with the skater component vtable and a physics core at `+0x78` (as `pose_sync`; console log: `capture local
  150` per 5 s while skating);
- pose buffer by `pose_sync_buffer` (395 bones of 48 bytes `{scale, quaternion xyzw, position}`, parent-local). Console log: `bone count 395`,
  bone 1 = world position of the skater (`627.144 199.019 1062.782`, same as the entity transform), bone 0 identity: composing from the root
  gives world space, as on PC.
- Joints copied from ReSkate (`Animation/Dingo/AnimBase_Default_Skeleton`): chain `0 1 7 42 43 44 45 101 102 103` (Head 103), face 107,
  eyes 108 / 109. **`à vérifier`**: the skeleton asset is the same game data, but the PS4 indices were not checked; the eye-distance shape
  check (0.03..0.15 of the head scale) refuses a wrong chain instead of placing the camera.
- Hide head: the head joint scale is set to 0.001 after the original (ReSkate `first_person_hide_head`). On PS4 the original already
  converted the bones to rig matrices when `byte [comp+0xd8]` is set (the log shows `flag d8 0` for the skater): whether the drawn mesh reads
  the buffer later is **not known**; if the head stays visible, this is why.

## Not ported / differences

- PC captures the head on a render hook (`first_person_on_render`) and hands it to the camera in the same frame; PS4 reads the pose in the
  client tick (one frame late, possibly while a worker evaluates it: the finite and shape checks refuse a torn pose, the last view is kept).
  **2026-10-31, console**: ported. The local skater's holder (component `+0xa8`) goes through `board_render_pose` on the client tick's
  thread (`first person: the local skater's render pose seen … on the tick's thread`); the camera is placed there from the drawn pose,
  and the user reports a clean view. The tick still places it when the render path has not run for 100 ms.
- Spring arm: not ported. "Third person on foot" (`board_only`) is ported; first person in the R3 camera cycle is ported and works on console (2026-10-31).
- Settings are not saved (PC `ReSkate.FirstPerson.*` in the profile); the toggle is off each boot.
- Freecam (`freecam.c`) and first person share the FreeCamera: each takes it only from mode 0 and lets go when the mode is no longer 1,
  so the one that holds it keeps it and the other waits.
