# multiplayer: remote players' collision capsules — 1.29 (started, nothing usable yet)

- Reference: ReSkate `Extension/Multiplayer/Remote/remote_collision.cpp`, PC `addr::remote_collision` (`Engine/Game/Build/20260929/remote_collision.h`):
  16 FBPhysics natives (allocate body, capsule, motion type, category masks, transform, velocities, wake, handle checks), the client
  physics world global, retail's remote skater proxy (`0x1043390`, remote branch `0x10451f0`), core flag `+0x40e1`.
- Tool: IDA 9.4 MCP, `tools/ida/eboot_129.i64`. Offset `addr.h` = IDA ea - `0x400000`.
- **Nothing here is validated on console. Nothing is in `addr.h`.**

## Found

| Name (IDA) | IDA ea | PC counterpart | Confidence |
|---|---|---|---|
| `rs_skater_core_set_party_collision` (`sub_C25C10`) | `0xc25c10` | `0x102aad0` | `probable` |

- `(core, on)`: first store `byte [core+0x40e0] = on` (PC `core_party_collision` `+0x40e1`), then rebuilds the skater's bodies with the
  preset hash `0xe6686c9c` (the PC remote proxy branch loads the same hash). Only 3 functions of the eboot hold that hash as a
  `mov`/`cmp` pair: `sub_BDDA90`, `sub_BE9260`, `sub_C25C10`.

## Why the PC natives do not port as they are

- The PC accessors (`set_categories` `[[world+0x28]+0xfe8]`, `set_collides_with` `+0xff0`, `set_shape_owner` `+0x1008`, `body_valid`
  `[world+0x680]`) have no small PS4 counterpart: no function under 0x60 bytes reads `+0xff0`, and the PS4 code inlines the handle checks.
- The handle checks inlined in `sub_C25C10` read other world offsets: body generation `[world+0x6a8]`, shape generation `[world+0x680]`,
  world state `[world+0x28]` bitmap `+0xf58` and generation bytes `+0xff8`. The FBPhysics world layout differs from PC.

## Next

Find the PS4 body / shape creation functions from the callers of `sub_BDA820` (called by `sub_C25C10` with the body storage, two
context pointers, a hash and a descriptor) and the category writes in `sub_BDDA90`; then map each of ReSkate's 16 natives, or write the
masks directly once the state layout is proven.
