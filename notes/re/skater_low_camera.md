# Low camera: UseHighCam, the camera height button, the plugin's low camera (1.29)

Confidence: **`probable`** for the facts below (IDA `eboot_129.i64` and the console log of 2026-10-27); the plugin camera is
**untested on console**. No new address: the camera is driven with the Freecam entries (`skater_freecam.md`), the option
with the native settings entries (`profile_native_settings.md`).

ReSkate: `Engine/Game/Skater/first_person_cycle.h`, `Extension/Settings/local_native_settings.cpp`
(`replace_camera_height`), `Extension/Skater/client_debug.cpp` (`first_person_camera_height_write`). ReSkate's real "low cam"
(Trainer camera tab, "SunJay's Low Cam" numbers: distance, height and side of the low / high / on-foot cameras) is only in
`Extension/Trainer/CHANGELOG.md` v0.4.0: its code is not in the reference submodule.

## What the eboot says

| item | IDA | offset | note |
|---|---|---|---|
| string `UseHighCam` | `0xa5a1959` | `0xa1a1959` | the only string with `HighCam` / `LowCam` / `CameraHeight` in the binary; no code xref |
| option-name table (20 names, `FlickItSensitivity` ... `StoredNametagsEnabled`) | `0xbe59f70` | `0xba59f70` | `UseHighCam` is entry 9 (`0xbe59fb8`); entries hold module offsets |
| only reader of that table, `sub_2011C30` | `0x2011c30` | `0x1c11c30` | copies those 20 options between two option sets (`sub_3355CA0(..., &table, 20)`) when `DingoOnlineSettings+0x2f7` is set: profile sync, not the camera |

- `gp_use_high_cam` (the user value the game writes beside it) is not a string of the binary either: both names come from
  data (a profile option asset: key `+0x30`, group index `+0x38`, type `+0x20`, default box `+0x20/+0x28`).
- Every caller of `rs_native_setting_get` / `rs_native_setting_set` (23 / 17) is either an expression native (no direct
  caller, reached from the native tables `0x2e0d4xx`, `0x2f4d4xx`, `0x2f504xx`, `0x2fc40xx..0x2fc45xx`), the placement
  settings (`qword_CA76F88` users `0x2452c30`, `0x2479070`, `0x2479a00`, `0x247bf30`) or UI/language natives (`0x23a8e10`,
  `0x23a92d0`). The bool writer `sub_25D3FC0` (`0x25d3fc0`) boxes the bool and calls the setter; the graph read/write nodes
  `sub_2591DD0` / `sub_2591F90` copy the value into the graph's own storage (`memcpy` to the node output). So the camera
  height is decided in the data-driven camera graph (`SkaterCameraState_*`, `OnBoardAirCameraParam_*`,
  `CameraParamType_*` enums), which keeps its own copy. No native code holds the low / high camera distances.

## What the console log says (2026-10-27)

- `UseHighCam` (location 2) and `gp_use_high_cam` are written together on each R3 press, including the press that opens the
  overlay menu (`overlay: menu OPEN` then `UseHighCam saved` 39 ms later): opening the menu flips the game's camera height.
- The saved value is `false` (low) in `profile.sqlite3` (`/settings/native_profile_options/2`, and `options/gp_use_high_cam`).
- The old getter-side forcing never logged `UseHighCam forced low`: after a write the game does not read the option back
  through `native_setting_get` (the graph uses its copy). The read happens only when the graph loads it.
- Spectate measured the game's own framing: 3.0 m behind, 0.8 m up, pitch -11 degrees, FOV 65.

Conclusion: the player already had the game's low camera; forcing `UseHighCam` cannot make it lower.

## Plugin (`low_camera`, `src/features/skater/low_camera.c`)

- The UseHighCam write is replaced like ReSkate's `replace_camera_height` (setter hook, true -> false), so R3 and the menu combo
  no longer raise the game's camera while the option is on.
- The view itself: the FreeCamera, taken from player-camera mode 0 like first person (`camera_mode_switch(ctrl, 1)`,
  `free_camera_set_transform` every client tick), framed rigidly from the local skater root (`pose_sync_local_root`):
  `lc_distance` 2.3 m behind, `lc_height` 0.45 m up, `lc_pitch` -6 degrees (menu.ini numbers, no rebuild), heading after the
  direction of travel (above 1 m/s, 0.25 s lag), start behind the way the skater faces. Given back (mode 0) as soon as
  first person, Freecam or spectate is wanted, the option is off or the root is missing; forgotten untouched when the game
  changes the controller / camera or sets another mode.
- Not done: wall avoidance and smoothing of the game's camera (they live in the graph), hand-back on foot (the physics state
  is private to first person), the game's own low-camera numbers (would need the camera graph's EBX instances at runtime).
