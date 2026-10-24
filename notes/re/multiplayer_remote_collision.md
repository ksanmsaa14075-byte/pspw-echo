# multiplayer: remote players' collision capsules — 1.29

- Reference: ReSkate `Extension/Multiplayer/Remote/remote_collision.cpp`, PC `addr::remote_collision` (`Engine/Game/Build/20260929/remote_collision.h`):
  16 FBPhysics natives, the client physics world global, retail's remote skater proxy (`0x1043390`, remote branch `0x10451f0`), core flag `+0x40e1`.
- Tool: IDA 9.4 MCP, `tools/ida/eboot_129.i64` (renames + comments, saved). Offset `addr.h` = IDA ea - `0x400000`. PC read with `objdump`.
- **Nothing here is validated on console.**

## Result

| Name (IDA) | IDA ea | `addr.h` | PC counterpart | Confidence |
|---|---|---|---|---|
| `rs_physics_allocate_body` (`sub_4FD71F0`) | `0x4fd71f0` | site `physics_allocate_body` `0x4bd71f0` | `allocate_body` `0x266a6c0` | `sûr` (assert string) |
| `rs_physics_create_shape` (`sub_4FDAC00`) | `0x4fdac00` | site `physics_create_shape` `0x4bdac00` | `create_capsule` `0x266ace0` | `probable` |
| `rs_physics_set_motion_type` (`sub_50738D0`) | `0x50738d0` | site `physics_set_motion_type` `0x4c738d0` | `set_motion_type` `0x25daa90` | `probable` |
| `rs_physics_set_center_of_mass` (`sub_50742E0`) | `0x50742e0` | site `physics_set_center_of_mass` `0x4c742e0` | `set_center_of_mass` `0x25d9180` | `probable` |
| `rs_physics_set_transform` (`sub_5073CB0`) | `0x5073cb0` | site `physics_set_transform` `0x4c73cb0` | `set_transform` `0x25dc000` | `probable` |
| `rs_physics_set_linear_velocity` (`sub_5074600`) | `0x5074600` | site `physics_set_linear_velocity` `0x4c74600` | `set_linear_velocity` `0x25da600` | `sûr` (same state offsets) |
| `rs_physics_set_angular_velocity` (`sub_50747B0`) | `0x50747b0` | site `physics_set_angular_velocity` `0x4c747b0` | `set_angular_velocity` `0x25d8530` | `sûr` (same state offsets) |
| `rs_physics_wake_body` (`sub_50736F0`) | `0x50736f0` | site `physics_wake_body` `0x4c736f0` | `wake_body` `0x25d3360` | `sûr` (same code) |
| `rs_skater_capsule_body_create` (`sub_BDA820`) | `0xbda820` | — (model) | skater physical capsule build | `probable` |
| `rs_skater_core_set_party_collision` (`sub_C25C10`) | `0xc25c10` | `ADDR_CORE_PARTY_COLLISION` `0x40e0` | `0x102aad0`, `core_party_collision` `+0x40e1` | `probable` |

First 16 bytes (32 in `addr.h`):
- allocate_body `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec`; create_shape the same 16 then `18 4c 8b 7d 10`;
- set_motion_type `53 4c 8b 07 8b 47 08 41 ba 01 00 00 00 49 8b 50`; set_center_of_mass `48 8b 07 31 d2 41 ba 00 00 00 00 48 8b 40 28 44`;
- set_transform `8b 06 f7 d0 a9 00 00 80 7f 0f 84 fa 01 00 00 8b`; linear / angular velocity `8b 06 f7 d0 a9 00 00 80 7f 0f 84 49 01 00 00 8b`;
- wake_body `48 8b 07 8b 4f 08 48 8b 40 28 89 ca c1 e9 05 83`.

Data layout (`ADDR_PHYS_*`, same offsets as PC unless said): state `[world+0x28]`; body inverse mass `[state+0x980]`, flag bits
`[state+0xaa0]`, body generation `[world+0x680]`; shape in-categories `[state+0xfe8]`, collides-with `+0xff0`, owner `+0x1008`, allocated
bits `+0xf58`, generation bytes `+0xff8`; filter range `[state+0x1bcc, +0x1bd0)`, world shape test `[world+0xa48]`, changed bits
`[world+0xaf0]` and count `[world+0xaf8]`. Skater core: party collision byte `+0x40e0`, its body handle `{world, index, generation}` at `+0xa70`.

## Evidence

- Assert strings name the FBPhysics functions: `uint32_t fb::FBPhysicsWorld::allocateBody()` only in `sub_4FD71F0`,
  `uint32_t fb::FBPhysicsWorld::allocateShape()` in `sub_4FDAC00` (and two others).
- `rs_skater_capsule_body_create` (hash of `FBCorePhysicalCapsule_Body`) builds the skater's capsule, the model followed:
  `body = allocateBody(world)` (handle in `rax:rdx`), `set_motion_type(&body, 3)`, `[state+0x980][idx] = 1 / mass` (PC `set_body_980`),
  `set_center_of_mass(&body, &desc+0x10)`, clear bit `[state+0xaa0]` (PC `clear_body_aa0`), the wake sequence
  (`bts [state+0x9f8]`, `[state+0xb28]`, `[world+0xb80]`, `sub_5073760` = `rs_physics_wake_body` inlined), then
  `shape = create_shape(world, xmm0 radius, xmm1 half length, rdx body index, ecx 1, r8b 1, r9 &centre, [rsp] &rotation)` (returns
  `rax = world`, `rdx = index | generation << 32`), then the two masks written inline with the filter-changed notification (PC
  `set_categories` / `set_collides_with` write the same field then call `0x14269dbd0`).
- Shape arrays filled by `create_shape`: body index `+0xf98`, `+0xfa0` = ecx, kind byte `+0xfb0` = r8b, centre `+0xfb8`, rotation
  `+0xfc8`, radius `+0xfc0`, half length `+0xfd0`, and `-1` in `+0xfe8`, `+0xff0`, `+0x1000`, `+0x1008` (PC: categories, collides-with, owner).
- Capsule axis: the caller turns the canonical axis X onto the wanted direction (shortest arc from X; constants `(0,1,0)` / `(0,0,1)` for the
  axis, `0.5` for the centre). `à vérifier` on console that X is the capsule's long axis.
- `set_motion_type`: 2 sets `[state+0xa20]` and clears `+0xa08` / `+0xa80`; the getter `sub_5073690` returns 3 for `+0xa08`, 2 for `+0xa20`,
  else 1 (PC: 1 fixed, 2 keyframed, 3 dynamic).
- Velocity setters: three finite checks, then the same state fields as PC (`+0x930`/`+0x990` linear, `+0x940`/`+0x998` angular).
- `set_center_of_mass`: same state fields as PC (`+0x900` .. `+0x928`). `set_transform`: 7 finite checks (quaternion + position), as PC.
- Handle checks inlined in `sub_C25C10`: body `[world+0x680][idx] == gen` (PC `body_valid`), shape bit `[state+0xf58]` and
  `[state+0xff8][idx] == gen`; the core keeps a drive at `+0xa60` (generation `[world+0x6a8]`), its body at `+0xa70`, its shape at `+0xa80`.
- Party collision: `sub_C25C10(core, on)` stores the byte `+0x40e0` first; its only caller is the thunk `sub_C261D0` (`this - 0x4a0`) of
  the derived skater core's vtable group (`0xbc58e28`). Party collision on adds bit 21 (RemoteCharacterProxy) to the local masks (`| 0xA00010`
  vs `| 0x800010`), as PC.

## How OrbiSkate uses it (`src/features/multiplayer/remote_collision.c`, `mp_collision`)

ReSkate's capsules with the PS4 calls: per remote player within 40 m, when both players have the game's party collision on (the sender's
flag rides in the `'B'` datagram), a keyframed capsule (radius 0.5, 0.15..1.45 m above the root, upright) and one along the board (radius
0.12, half length 0.3, the board's rotation), categories `1<<21`, collides with `(1<<28)|(1<<26)`, placed every client tick with the
speed since the last one. With the party collision off nothing in the physics world is touched. To check on console:
`remote collision: client physics world ...`, `slot N capsules made`, and bumping into the other player.
