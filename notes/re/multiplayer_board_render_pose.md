# multiplayer: the board render pose (remote boards' bones) — 1.29

- Reference: ReSkate `Extension/Multiplayer/Remote/native_skater.cpp` (`render_pose_hook`, `apply_render_pose`, `capture_local` board part),
  `native_pose_layout.h` (`read_native_pose_layout`, `read_native_board`). PC `addr::`: `engine::board_render_pose` `0x2e48610`
  (prefix `48 89 5c 24 18 48 89 74 24 20 57 48 83 ec 60`), `native_skater::board_render_pose_interface_vtable` `0x63db790` (slot `+0x10`),
  `engine::board_holder_vtable` `0x63db690`, `native_skater::enable_board_resources` `0x2e4c430` (holder slot `+0xf8`).
- Tool: IDA 9.4 MCP, `tools/ida/eboot_129.i64` (renames + comments, saved). Offset `addr.h` = IDA ea - `0x400000`.
  PC code read with `objdump` on the reference `Skate.exe`.
- **Nothing here is validated on console.**

## Result

| Name (IDA) | IDA ea | `addr.h` | PC counterpart | Confidence |
|---|---|---|---|---|
| `rs_board_render_pose` (`sub_5F260F0`) | `0x5f260f0` | site `board_render_pose` `0x5b260f0` (hooked) | `board_render_pose` body | `probable` |
| `rs_board_render_pose_iface` | `0x5f26490` | `ADDR_MP_BOARD_RENDER_IFACE` `0x5b26490` | `board_render_pose` (MSVC takes `holder+0xc0`) | `probable` |
| `rs_board_render_pose_interface_vtable` (`off_BFD0480`) | `0xbfd0480` | `ADDR_MP_BOARD_RENDER_IFACE_VTABLE` `0xbbd0480` | `board_render_pose_interface_vtable` | `probable` |
| `rs_board_holder_vtable` (`off_BFD0340`) | `0xbfd0340` | `ADDR_MP_BOARD_HOLDER_VTABLE` `0xbbd0340` | `board_holder_vtable` | `probable` |
| `rs_board_enable_resources` (`sub_5F3F4E0`) | `0x5f3f4e0` | — | `enable_board_resources` | `sûr` (read) |

First 16 bytes of `rs_board_render_pose` (32 in `addr.h`): `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec`, then `78`
(17-byte prologue displaced by the hook, no RIP-relative operand; the 7 bytes after it are `mov rax, cs:__stack_chk_guard`).

## Evidence

- Holder vtable: the PC enable function holds the constants `0xbf0f9789` (system lookup) and `0x7839a8ed`. The PS4 eboot holds `0x7839a8ed`
  in two functions only; `sub_5F3F4E0` reads `0xbf0f9789` (`-1089497207`), tests `byte [this+0x28] & 8`, then byte flags and
  `[this+0xb8]` as PC (`[rcx+0x28]`, `[rcx+0x1dd]`, `[rcx+0x94]`, `[rcx+0xb8]`; a few byte fields 8 lower on PS4). The only vtable holding it is
  `0xbfd0340` at `+0x100` (PC `+0xf8`: Itanium has two destructor slots, MSVC one), the slot `rs_skateboard_source_event` calls on `[E+0xe8]`
  with `(holder, 1)` (`multiplayer_remote_board.md`).
- Interface: the holder destructor `sub_5F25D00` writes `off_BFD0340` at `+0`, `off_BFD0480` at `+0xc0` (PC: the interface at `holder+0xc0`),
  `off_BFD04B8` at `+0xc8`. Slots of `off_BFD0480`: `+0` / `+8` destructor thunks (`add rdi, -0xc0`), `+0x10` `lea rax, [rdi-0xc0]; ret`,
  `+0x18` `rs_board_render_pose_iface`, `+0x20` `mov rax, [rdi-8]; mov byte [rax+0xfc], 1`. `rs_board_render_pose_iface`:
  `add rdi, -0xc0; call rs_board_render_pose; mov al, 1; ret` (PC returns `bool` true the same way). It is the only caller of `rs_board_render_pose`.
- Body, matched with PC `0x2e48610` (where `this` is `holder+0xc0`): PC `[rcx+0x114]`/`[rcx+0x110]` (render handle, dirty) = PS4 `[holder+0x1cc]`/
  `[holder+0x1c8]`; PC `[rbx-0x48]` (rig = holder `+0x78`) = PS4 `[holder+0x78]`; then the same stores into the RenderPoseData:
  `out[0] = [[rig+0x138]+0x88]`, `out+0x10 = byte [rig+0x48] ? [rig+0xd0] : 0` (PC: "publishes rig+0xd0 at RenderPoseData+0x10").
  The same rig fields (`byte +0x48`, `+0x138`, `+0xd0`) are read by the board source update `sub_1F28620` on `[holder+0x78]`.
- Pose buffer: the rig is `[holder+0x78]`, decoded as the skater's (`pose_sync_holder_buffer`, ReSkate `read_native_pose_layout` takes the
  holder for both). Bone count = skeleton definition `[rig+0x18]` vtable `+0x90` (as the skater, `multiplayer_skater_anim_update.md`); 16 expected
  (ReSkate `board_bones`).

## How OrbiSkate uses it (`src/features/multiplayer/remote_board.c`)

- Send: with each pose, the local board's 16 bones (48 B each, as the buffer holds them) follow the board matrix in the `'B'` datagram
  (flag 2). Sent only if the holder vtable is `ADDR_MP_BOARD_HOLDER_VTABLE` and the skeleton has 16 bones.
- Hook (`mp_remote`): after `rs_board_render_pose`, for a remote board's holder only, if its skeleton definition is the local board's and
  `[RenderPoseData+0x10]` is the buffer decoded from the holder (ReSkate's check): scale.xyz, rotation, position.xyz of each bone are written,
  w lanes left alone. Before hooking, slot `+0x18` of the interface vtable must hold `rs_board_render_pose_iface`.

To check on console: `remote board: local skateboard skeleton ..., 16 bones`, `board_render_pose installed`,
`remote board: slot N bones written to the renderer`, and that the remote player's feet stay on the deck.
