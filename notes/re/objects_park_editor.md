# Park editor: named sets, view pick, native move (1.29)

Reference: `Extension/Objects/ParkEditor/` (`park_object_sets.cpp`, `world_pick.cpp`, `park_editor_runtime.cpp`
`move_existing`), `Engine/Game/World/park_editor.h`. Plugin: `src/features/profile/park_editor.c`. Level: `written, untested`
(nothing `validé console`). This note adds **no address** to `src/build/`.

## Named sets (plugin only, no address)

- Folder `/data/OrbiSkate/object_sets/`, one file `<name>.set` per set. ReSkate keeps `<profile>/object_sets/<name>.park.json`; ours is
  text: first line `OrbiSkateSet 1`, then one object per line, `item x y z qx qy qz qw` (`%.9g`, position relative to the anchor).
- Anchor: the selected object when the set was saved (the same as the in-memory SAVE SET that was validated on console 2026-11-04),
  not ReSkate's footprint centre (`anchored_set`). Objects within 4 steps of it are included.
- Name: 1-47 characters of letters, digits, space, `_`, `-`, no leading or trailing space (ReSkate `valid_park_name`: 1-64). At most 32 sets
  (ReSkate: 256). Typed with the system keyboard (`ime.c`).
- Write through `<name>.tmp`, fsync, rename. Read refuses a damaged file (bad magic, non-finite number, quaternion norm outside
  0.5..1.5 squared, position beyond 1e4) and leaves the set in memory as it was.
- Placing is the existing queue (`placements_edit`, one object per tick, id 0): the item must be installed and the map ready, else the
  rest of the set is dropped (log `park editor: ...`).
- Host check (`cc` with sceKernel* mapped to POSIX): write then read gives identical floats; a `nan` line and a missing file are refused.

## View pick (plugin only, no address)

`AT VIEW` = `PARK_EDIT_PICK`: `rs_view_pose` (the camera matrix, rows right / up / back / position, as nametags) on the game thread
(client tick). The ray is origin = row 3, direction = -row 2. An object qualifies when its saved origin is 0.5..200 m ahead and within
`max(0.75 m, 0.07 * distance)` of the ray; the smallest angle wins. It is not ReSkate's `world_pick` (a physics raycast, then the hit body's
entity): an object whose origin is far from where the crosshair rests (a long rail, a ramp's base) can be missed. Aim with the Freecam, open
the menu, press AT VIEW.

## Native move: blocked

ReSkate's `move_existing` (`park_editor_runtime.cpp`) needs, for the selected entity: the placement resolve and query functions
(`read_object_pose`), the physics component query (PC `0x6fd220`), the physics body setter (PC `0x25dcbf0`), the transform setter (PC
`0x287c980`) and the notification source global (PC `0x74d5868`), plus the byte checks of `movement_contracts`.
None has a PS4 equivalent in `notes/re/` or `addr.h`, and the IDA MCP did not answer in the session of 2026-11-11 (the auto mode
classifier refused `list_databases`, a hook rewrote its input), so nothing was searched. Per CLAUDE.md no address is invented: the
editor keeps the delete + create path (`placements_edit`), whose cost is the visible respawn of the object.

Next, when IDA answers: `rs_placement_apply` (`0x22ee010`) already writes the pose into the component (`+0x10`, `+0x20`...), so the transform
setter is probably a callee of it or of the BuildKit component; find the physics body setter from the dropper movement code (PC
`0x7c63f0`), and the picking functions (`body_entity`, `body_valid`, PC `0x3d09a20`, `0x25d7e00`, `0x25d5430`) for a physics ray.
