# Skater teleport (1.29) — confidence `validé console` (2026-10-31: SANDBOX > TELEPORT, near and far)

ReSkate: `Extension/Profile/local_profile_objects.cpp` (`teleport_local_skater_transform`), `Extension/Objects/local_placements_runtime.cpp`
(`update_position_teleport`), `Build/20260929/profile.h` (`placement_teleport_contract` `0x565010`, `placement_transition_contract`),
`local_placements.h` (`teleport_manager` `0x71ee790`: pointer, first u32 is 0 while idle). IDA `eboot_129.i64`, 2026-10-27.

| item | IDA | `addr.h` | proof |
|---|---|---|---|
| `teleport_request` | `0x1fc8e40` | `0x1bc8e40` | logs `"[TeleportManager] requestTeleport. Transform: %s"` (`0x1fc8eb1`). Signature `(manager, float[16] transform, int mode, transition*)` as PC. 32 bytes `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec 58 02 00 00 48 8b 05 d5 cb 27 0a 48 89 8d a0 fd` |
| `local_skater_transform` (`rs_local_skater_transform`) | `0x25afbd0` | `0x21afbd0` | `(float out[16])`, rdi = out (`mov rbx, rdi`). Finds the local player (key `0xBF0F9789`), copies its 64-byte world matrix from the pose (`[v+112]`, `+32*[+9] + 64*[+10] + 0x10`); without a skater: identity rows, zero translation. Called by `requestTeleport` itself (`0x1fc93ca`) to compute the distance to the target; other callers `0x1fc2ede`, `0x1fc654e`, `0x28c06be`, `0x2ecdd03`, `0x36e08d0`, `0x37c8420`, `0x37caa58`. 32 bytes `55 48 89 e5 41 56 53 48 83 ec 30 4c 8b 35 4e 5e c9 09 48 89 fb 49 8b 06 48 89 45 e8 c7 45 c8 89` |
| manager pointer | `qword_CA261E8` | `ADDR_TELEPORT_MANAGER` `0xc6261e8` | read by every caller (`0x25aff23`, `0x1fb066d`, ...), written at `0x274a275`, cleared at `0x274bcf8` |
| transition release | `rs_object_release` `0x77c9950` | site `object_release` (already there) | the caller `sub_25AFD80` (`0x25aff5a`) passes `[rbp-0x50]` zeroed (`vmovups xmm0=0`), then calls `rs_object_release` on it: no constructor needed |

## How the manager runs (decompiled, 1.29)

`requestTeleport` copies the transform to `manager+0x10` (64 bytes), stores `mode` (a3) at `+96`, the transition asset at `+104`
and its two modes at `+112`. It calls `local_skater_transform` and sets `+80` = distance² > `TeleportSettings+0x2c`²
(`TeleportDistanceToShowTransitionScreen`: "expecting full presentation transition"). With a null transition asset it skips state 1
and calls `rs_teleport_begin_quality` (`0x1fc9db0`) at once:

- `+96 == 0`: `rs_teleport_do_or_wait_player` (`0x1fca650`) → `rs_teleport_apply` (`0x1fcbae0`) the same tick (or state 8
  `WaitingForPlayer` without a local skater).
- `+96 != 0`: adds the streaming agent `"Teleport"` at the target (`sub_9DAE4D0` on `qword_CF3A170`), state 2 `WaitingToCheckQuality`.
  The update `rs_teleport_manager_update` (`0x1fca7e0`) then goes 2 → 3 `CheckingQuality`, which registers the check
  `"teleportManagerIsWorldCurrentlyLoading"` with the mode and a timeout (transition asset `+0x34`, else `30.0f` at `0xA529D0C`).
  The streaming wait at the target is here: **the seconds the user sees**. Then 4/5 (transition out if `+80`), apply.

`rs_teleport_apply`: ground check `sub_1FC3390(..., manager+0x10, &out)` (replaces the transform when it hits), re-orthonormalizes
the three rows and writes them with the translation to the skater (`+0x790..+0x7C0`, flag `+2000`), logs
`"[TeleportManager] Teleported the local skater to: %s"`, state 6 `WaitingToRemoveAgent` → 7 (removes `"Teleport"`) → 0 `None`.

Every game caller passes mode 1 (`0x1f8e7a8`, `0x1fb06a0`, `0x25aff5a`, `0x25b056c`, `0x37961b1`, `0x37a2c25`). The game's rotation
rows are written as given: an identity rotation turns the skater to face +Z, and the camera swings round behind it.

## Plugin

`rs_skater_teleport*` (`skater_api.c`) queues a transform; the client tick (`rs_skater_teleport_tick`, game thread) sends it once the
manager's first u32 is 0 (5 s, then dropped), as ReSkate. At send time it reads `local_skater_transform`: `rs_skater_teleport` keeps
the skater's heading (forward row flattened on XZ, upright rows), and a target within 100 m of the skater uses mode 0 (no streaming
wait, the area is loaded); farther, or without the site / a skater, mode 1 as the game. The log prints distance, mode, then each
manager state change with the ms since the request (diagnostic). TELEPORT TO FREECAM takes the freecam position and gives the camera back.

Not checked: that mode 0 never drops the skater through unstreamed collision near the 100 m limit; the meaning of modes 2-3 (from a
transition asset's `+0x30`); the "slower return with the map marker" (a native path the plugin does not call: see the state log of the
next test). Not tested on console.
