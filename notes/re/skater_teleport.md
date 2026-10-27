# Skater teleport (1.29) — confidence `probable`

ReSkate: `Extension/Profile/local_profile_objects.cpp` (`teleport_local_skater_transform`), `Extension/Objects/local_placements_runtime.cpp`
(`update_position_teleport`), `Build/20260929/profile.h` (`placement_teleport_contract` `0x565010`, `placement_transition_contract`),
`local_placements.h` (`teleport_manager` `0x71ee790`: pointer, first u32 is 0 while idle). IDA `eboot_129.i64`, 2026-10-27.

| item | IDA | `addr.h` | proof |
|---|---|---|---|
| `teleport_request` | `0x1fc8e40` | `0x1bc8e40` | logs `"[TeleportManager] requestTeleport. Transform: %s"` (`0x1fc8eb1`); sets `*(u32*)manager = 1` ("WaitingForTransitionOutBeforeQuality") and returns `[manager+124]`. Signature `(manager, float[16] transform, int, transition*)` as PC. 32 bytes `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec 58 02 00 00 48 8b 05 d5 cb 27 0a 48 89 8d a0 fd` |
| manager pointer | `qword_CA261E8` | `ADDR_TELEPORT_MANAGER` `0xc6261e8` | read by every caller (`0x25aff23`, `0x1fb066d`, ...), written at `0x274a275`, cleared at `0x274bcf8` |
| transition release | `rs_object_release` `0x77c9950` | site `object_release` (already there) | the caller `sub_25AFD80` (`0x25aff5a`) passes `[rbp-0x50]` zeroed (`vmovups xmm0=0`), then calls `rs_object_release` on it: no constructor needed |

Plugin: `rs_skater_teleport*` (`skater_api.c`) queues a transform (identity or heading about Y, translation row), the client tick
(`rs_skater_teleport_tick`, game thread) sends it once the manager's first u32 is 0 (5 s, then dropped), as ReSkate. TELEPORT TO FREECAM
takes the freecam position (`rs_freecam_position`) and gives the camera back.

Not checked: that the offline manager accepts the request (ReSkate says its local manager works offline); the layout of the transform
(PC row-major 4x4, translation at +48). Not tested on console.
