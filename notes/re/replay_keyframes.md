# Replay keyframes: framing segments (1.29) — confidence `probable` (manager, slot_build, slot_unwrap), `à vérifier` (rebuild), not ported

- Reference: `Extension/ReplayKeyframes/replay_keyframes.cpp`, `replay_curve.{h,cpp}` (σ smoothing), `replay_settings.cpp`;
  `Engine/Game/Build/20260929/replay_keyframes.h` (`session_rebuild` PC `0x62c500`, `segment_build` `0x60c7a0`, `slot_build`
  `0x60ec20`, `slot_unwrap` `0x61abd0`, `segment_eval` `0x6220d0`, `manager` `0x71f2130`, segment layout).
- Tool: IDA 9.4, `tools/ida/eboot_129.i64`, 2026-10-31. Module offset = IDA − `0x400000`.

## Addresses

| item | IDA | module offset | first 16 bytes | proof |
|---|---|---|---|---|
| `rs_replay_keyframes_manager` (pointer) | `qword_CA29C48` | `0xca29c48` | — | written once by `sub_274A6A0` (`0x274b17a`) right after it builds a 0xe0-byte object with `+0xc8 = 0x42820000` (65.0f) and `+0xd0 = 0x3F50624DD2F1A9FC` (0.001): the two constants PC's writer of `0x71f2130` stores (`0x14060d279`, `0x14060d256`). Only 2 code functions in the whole eboot hold the 0.001 immediate; only this one also holds 65.0f |
| `rs_replay_keyframes_session_rebuild` | `0x20f53b0` | `0x1cf53b0` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` | `(manager, int session)`: walks the EASTL map at manager `+8` (root `+0x18`, node key int `+0x20`; PC `+0x10`/`+0x20`: PS4 has a vtable at +0), builds each segment in a stack buffer `v322` (0x1f0) with `slot_build`/`slot_unwrap`, Behaviour at `+0x1e0`, Subject `+0x1e4`, slots `+0x000/+0x060/+0x0c0/+0x120` (the PC layout), copies them into a heap array of **0x1f0**-byte entries (`rs_allocate(496 * n + 16)`, `memcpy(.., 496)`), then sends them through `rs_replay_keyframes_component` vtable `+0x20` (`+0x18` releases the previous package). Frame `0x328` (PC `0x2f8`). Called by the replay natives (`0x20f3ea7`, `0x20f5159`, `0x25aaa8c`, `0x2ea94d1`). `à vérifier`: the PC function's identity rests on the shape, not on a string |
| `rs_replay_keyframes_slot_build` | `0x20ffca0` | `0x1cffca0` | `55 48 89 e5 41 57 41 56 53 48 81 ec 98 00 00 00` | `(key value, behaviour, subject, Slot* out)`: writes the time (double, from value `+0xf0`) at out `+0x40`, switches on behaviour 0/1/2 and subject 0/1/2 as PC `slot_build`; no manager argument on PS4. Called 4 times per segment in the rebuild (`v322[72]`, `[24]`, `[48]`, `[0]` = from, to, previous, next) |
| `rs_replay_keyframes_slot_unwrap` | `0x20ffb00` | `0x1cffb00` | `83 fa 01 74 47 85 d2 0f 85 8c 01 00 00 c5 fa 10` | `(adjust, reference, behaviour)`: `cmp edx,1` / `test edx` then subtracts the floats at `+0x48` as PC `slot_unwrap` (`test r8d; vmovss [rdx+0x48]`) |
| `rs_replay_keyframes_component` (pointer) | `qword_CA29C40` | `0xca29c40` | — | `sub_2104D30` allocates 1360 bytes, constructs with `sub_2102960` (names `"ReplayKeyframes"`, vtable `off_BD8E9E0`), stores it here. Vtable (module offsets): `+0x18` `0x1d06ea0`, `+0x20` `0x1d07110` (send segments), `+0x28` `0x1d07390` |

Renamed in IDA with the `addr::` comments.

## Differences from PC

- **`segment_build` is inlined** into the rebuild: there is no per-segment function to hook as ReSkate does. Port options:
  hook vtable slot `+0x20` of the component (swap the slot, as the plugin does for other vtables) and rewrite the 0x1f0-stride
  segment array before forwarding; or call the rebuild after a setting change (game thread) and patch the array there.
- Segment stride in the package is 0x1f0 (PC segment 0x1e8): the plugin must use the PS4 stride.
- `segment_eval` (PC `0x6220d0`) not looked for: ReSkate does not hook it.
- Not checked: the argument order of the `+0x20` send (decompiled `(component? , segments, &v323, ...)`): read its body before hooking.
