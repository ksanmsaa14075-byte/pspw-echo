# Replay keyframes: framing segments (1.29) — confidence `validé console` (2026-11-01: `key_smooth: hooked`, free camera keys smoothed in the replay editor)

- Reference: `Extension/ReplayKeyframes/replay_keyframes.cpp`, `replay_curve.{h,cpp}` (σ smoothing), `replay_settings.cpp`;
  `Engine/Game/Build/20260929/replay_keyframes.h` (`session_rebuild` PC `0x62c500`, `segment_build` `0x60c7a0`, `slot_build`
  `0x60ec20`, `slot_unwrap` `0x61abd0`, `segment_eval` `0x6220d0`, `manager` `0x71f2130`, segment layout).
- Tool: IDA 9.4, `tools/ida/eboot_129.i64`, 2026-10-31 and 2026-11-01. Module offset = IDA − `0x400000`.
- Port: `src/features/replay/key_smooth.c` (config `key_smooth`, default 0; menu SKATER > FREECAM > REPLAY EDITOR).

## Addresses

| item | IDA | module offset | first 16 bytes | proof |
|---|---|---|---|---|
| `rs_replay_keyframes_manager` (pointer) | `qword_CA29C48` | `0xc629c48` | — | written once by `sub_274A6A0` (`0x274b17a`) right after it builds a 0xe0-byte object with `+0xc8 = 0x42820000` (65.0f) and `+0xd0 = 0x3F50624DD2F1A9FC` (0.001): the two constants PC's writer of `0x71f2130` stores (`0x14060d279`, `0x14060d256`). Only 2 code functions in the whole eboot hold the 0.001 immediate; only this one also holds 65.0f. Not used by the port |
| `rs_replay_keyframes_session_rebuild` | `0x20f53b0` | `0x1cf53b0` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` | see "Rebuild" below. Called by the replay natives (`0x20f3ea7`, `0x20f5159`, `0x25aaa8c`, `0x2ea94d1`). Hooked (Detour, 20-byte prologue `push rbp … sub rsp,0x328`, no RIP use) |
| `rs_replay_keyframes_slot_build` | `0x20ffca0` | `0x1cffca0` | `55 48 89 e5 41 57 41 56 53 48 81 ec 98 00 00 00` | `(key value = node+0x30, behaviour, subject, Slot* out)`: writes the time (double, from value `+0xf0`) at out `+0x40`, switches on behaviour 0/1/2 and subject as PC `slot_build`; no manager and no time argument on PS4. Called 4 times per segment in the rebuild (`v322[72]`, `[24]`, `[48]`, `[0]` = from, to, previous, next), with esi/edx = the from key's node `+0x138` / `+0x148` (`0x20f57c8`) |
| `rs_replay_keyframes_slot_unwrap` | `0x20ffb00` | `0x1cffb00` | `83 fa 01 74 47 85 d2 0f 85 8c 01 00 00 c5 fa 10` | `(adjust, reference, behaviour)`: `cmp edx,1` / `test edx` then subtracts the floats at `+0x48` as PC `slot_unwrap` (`test r8d; vmovss [rdx+0x48]`) |
| `rs_replay_keyframes_component` (pointer) | `qword_CA29C40` | `0xc629c40` | — | `sub_2104D30` allocates 1360 bytes, constructs with `sub_2102960` (names `"ReplayKeyframes"`, vtable `off_BD8E9E0`), stores it here |
| component vtable | `off_BD8E9E0` (SCE_RELRO) | `0xb98e9e0` | — | slots hold module offsets: `+0x00` `0x1d036a0` (segment eval, below), `+0x18` `0x1d06ea0` (release), `+0x20` `0x1d07110`, `+0x28` `0x1d07390` |
| `rs_replay_keyframes_send` | `0x2107110` | `0x1d07110` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` | `(component, out, const Package*, u8 flag)`: vtable `+0x20` only (no code xref). Copies the package through `sub_21357C0(.., a3)`. Hooked by vtable slot swap |
| `rs_replay_keyframes_send_handle` | `0x2107390` | `0x1d07390` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` | `(component, u16 handle, const Package*)`: vtable `+0x28` only; reads package `+0x51` (`v3 = *(a3 + 81)`). Hooked by vtable slot swap |
| `rs_replay_keyframes_consume_package` | `0x21031a0` | `0x1d031a0` | — | reads package `+0x48` (transforms, 0x50 each) and `+0x40` (segments, 0x1f0 each), inserts the segments into the map at component `+0x520` (root `+0x530`), keyed by seg `+0x160` (the from slot time), node 544 = 0x30 + 0x1f0. Confirms the package layout |
| `rs_replay_keyframes_segment_eval_inlined` | `0x21036a0` | `0x1d036a0` | — | vtable `+0x00`; PC `segment_eval` inlined. Walks the `+0x520` map (r15 = node, segment = node + 0x30) |

Renamed in IDA with the `addr::` comments; database saved.

## Rebuild (session_rebuild, decompiled)

- Session map at manager `+8` (anchor), root `+0x18`, node key int `+0x20` (lower bound on `a2`).
- Transform map: session node `+0x30` anchor, first `+0x38`; copied as 0x50-byte entries (value 0x40 from node `+0x30`, time from node `+0x20`).
- Framing key map: session node `+0x60` anchor, first node `+0x68` (`_R15[12]`, `_R15[13]`). Per key node: value `+0x30`,
  time double `+0x120` (value `+0xf0`), Behaviour `+0x138`, Subject `+0x148`. EASTL successor as ReSkate's (`[0]` then leftmost
  through `[1]`, else climb through `[2]`), lines 974–994.
- Per key: segment built in `v322` (0x1f0): from `+0x120`, to `+0x060` (unwrapped against from), previous `+0x0c0`, next
  `+0x000`; `sub_20FF3A0` fills the k blocks `+0x1b0` (from) and `+0x180` (to); Behaviour `+0x1e0`, Subject `+0x1e4`; then
  `memcpy(.., 496)` into the DynamicArray `v325` (count at ptr−4 `& 0x7fffffff`, capacity ptr−8, empty = `qword_A72B030`).
- Package at `rbp−0x90`: `[0..0x40)` from session node `+0x90`; `+0x40` segments ptr; `+0x48` transforms ptr; `+0x50` byte;
  `+0x51` flags byte.
- Send (`0x20f6470`…): if word manager `+0x38` != 0, `component->vtbl[+0x28](component, handle, &package)`; else
  `component->vtbl[+0x20](component, &var_280, &package, byte_C748115)`, its result is the new handle; `+0x18` releases the old
  one. The package is a stack local: rewriting its segments before forwarding is what the game then plays.

## Segment eval (0x21036a0, inlined PC segment_eval)

- Switch on Subject (node `+0x214` = seg `+0x1e4`), virtual `[rax+10h]` calls for 2/4/5 as PC; from/to times node `+0x190` / `+0xd0`;
  switch on Behaviour (node `+0x210` = seg `+0x1e0`).
- Formula as PC: `m1 = (1 − k_from[k])·0.5·(to − previous)`, `m2 = (1 − k_to[k])·0.5·(next − from)` (constants `dword_A55D864`,
  `dword_A55D868`).
- Behaviour 1 lanes read in full: `{12,0} {13,1} {14,2} {4,4} {5,5} {6,6}` and the FOV lane `{21,10}` (node `0xe4/0x144/0x208/
  0x1d8/0x1a4/0x84`): the PC `behaviour_1_lanes`. Spot checks: behaviour 2 `{4,4}`, behaviour 0 `{8,4} {9,5}` as PC.
- Serializer `0x2e9ff30` writes the same fields (Behaviour `0x1e0`, Subject `0x1e4`, the slot vectors, times at
  `+0x40/+0xa0/+0x100/+0x160`, k blocks `0x180–0x1ab`, `0x1b0–0x1db`): the segment layout is PC's, padded to 0x1f0.

## Port (differs from ReSkate)

- No `segment_build` to hook: the plugin hooks the rebuild (flag + manager + session, on the calling thread) and the two send
  slots; while the flag is up on that thread it rewrites the Behaviour 1 segments of the package (`+0x40`, stride 0x1f0) with
  ReSkate's `smooth_segment` maths, then forwards. Each segment's from key is found by its time (seg `+0x160` = key time).
- Key slots are built with the game's `slot_build` on the game's own call (the rebuild waits on the send), as ReSkate does.
- A setting change is not followed by a rebuild (ReSkate rebuilds the session at once): it applies at the next key edit.
- Assumption carried from PC: Behaviour 1 is the free camera (`free_camera_behaviour`); its lanes match PC exactly.

## Searched without result

`0x2100ae0`, `0x2101770` (key at time, with `sub_2101EF0` a slot builder variant), `0x2101ef0`, `0x20b9530` (destructor),
`0x2972f40` / `0x2973f10` / `0x2974ae0` (serializers), `0x2ea0bb0` (vector insert); a scan for small spline functions (`0x5dd25d0`
etc., unrelated). PC `segment_eval` `0x1406220d0` and spline `0x140602a20` read with objdump.
