# multiplayer: skater animation component update (pose hook point) — 1.29

- Reference: `addr::native_skater::animation_update` PC `0xf96b80` (`Extension/Multiplayer/Remote/native_skater.cpp`, `animation_hook`).
  PC prefix `48 89 5c 24 18 48 89 74 24 20 57 48 81 ec c0 00 00 00`. `void update(component, const UpdateInfo*)`.
  ReSkate calls the original, then overwrites the skater's pose buffer (`apply_animation` -> `apply_skeleton` -> `write_bones`).
- Tool: IDA 9.4 MCP, `tools/ida/eboot_129.i64`. Offset `addr.h` = IDA ea - `0x400000`.

## Result — confidence `sûr` (identity), not validated on console

| Name | IDA ea | `addr.h` offset | First 16 bytes |
|---|---|---|---|
| `rs_skater_anim_update` (`sub_B9B6F0`) | `0xb9b6f0` | `0x79b6f0` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` |

32 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 58 48 8b 05 28 a3 6a 0b 48 89 fb 48 8b 00 48 89`.
The first 17 bytes (`push rbp` .. `sub rsp,0x58`) have no RIP-relative operand; byte 17 starts `mov rax,[rip+..]`. A Detour that
displaces up to 17 bytes is safe. SysV: `rdi` = component, `rsi` = UpdateInfo.
Size `0x2fb`. IDA did not turn the code just after it (`0xb9b9f0..0xb9bcdb`) into functions (see `multiplayer_skater_component.md`).

## Evidence

1. Stored in vtable `off_BC54DC8` (= skater component, see `multiplayer_skater_component.md`) at slot offset `+0x140`
   (`0xbc54f08`). PC: the component update passes sit at `+0x138..+0x168` (`puppet_cost.h`); PS4 is shifted by one slot
   (Itanium has two destructor slots), so `+0x140` = PreSim, like `+0x138` on PC. Only code xref: that data slot.
2. Same body as PC (decompile `sub_B9B6F0`):
   - `core = [this+0x78]`; if non-null: `core_sub = vfunc(+0x1b0)(core)` (PC: `(core+0x4a0)->vtable[+0x48]`), then the
     word `[this+0x70]` (PC `+0x68`) is lazily filled from a global service (`qword_C82DE10`, vtable `+80/+24/+32`), then
     `vmovups ymm,[rax+0x4720]` and `[rax+0x4740]` (exactly the PC constants `0x4720` / `0x4740`) go to the service
     (`+48`); then `sub_C5DFA0(this)` with `dt = [update+8]` when `[this+0x78]` and `[this+0x80]` are set (PC `0x14100c550`
     with `xmm1 = [rdx+8]`).
   - `if (byte [this+0xd8])` (PC `[rbx+0xd0]`): walks the pose bones and, for each bone from `start` to `count`, converts the
     TRS (quaternion at +0x10, position at +0x20, scale at +0) into a 3x4 matrix and calls `rs_rig_set_bone_matrix(rig, matrix, i)`.
3. Field map PC -> PS4 for the component (all +8): physics core `+0x70 -> +0x78`, word `+0x68 -> +0x70`, holder `+0xa0 -> +0xa8`,
   flag `+0xd0 -> +0xd8`. `+0x18` (collection back-pointer) and `+0x10` (slot byte) do not move.

## Pose buffer (what the hook reads and writes) — `probable`

From the loop of `rs_skater_anim_update` and from `rs_rig_set_bone_matrix`:

```
holder = [component + 0xa8]            ; PC +0xa0
rig    = [holder + 0x78]               ; same as PC
def    = [rig + 0x18]                  ; same as PC (PS4: used by the virtual calls below)
header = [rig + 0x20]                  ; same as PC (rs_rig_set_bone_matrix reads [rig+0x20] = a1+32)
tagged = u64 [header + 0x10]           ; tag = tagged >> 60 (0: absolute, 1: relative to header+0x10), value = (i64)(tagged << 4) >> 4
table  = tag ? header + 0x10 + value : value
index  = i32 [table]                   ; signed; the live 395-bone skater uses -1
offset = u32 [table - 32*index + 40]   ; for index -1: table + 0x48 (PC native_pose_layout: (10 - index*8)*4 = 0x48)
start  = u16 [header + 0x1c]           ; data offset (PC: if 0, address = offset)
buffer = start ? header + start + offset : offset
bone i = buffer + 0x30*i : { float scale[4], float rotation[4] (xyzw), float position[4] }   ; NativeBone
count  = def->vtable[0x90](def)        ; PC: vtable +0x78 (animation_count_getter)
first  = (def->vtable[0x38](def))->u32[+8] + 1   ; PC: vtable +0x20 -> [+8] + 1 (first non-root bone converted)
```
The bone stride (48) and the three 16-byte lanes are visible in the loop: `[r13-0x20]` scale xyz, `[r13-0x10]` quaternion,
`[r13]` position, with `r13 = base + 48*i + 32`. PS4 reaches the layout object through a virtual call on the definition
(`def->vtable[+0xa0]`, PC `+0x90`); both ends should return `header`. **To verify on console**: compare the virtual call result with `[rig+0x20]`.
Not found: a standalone `animation_count_getter` function (the count is a virtual call; call it through the vtable like the game).

## How OrbiSkate uses it

- Local capture: in the hook, after the original, the local skater is the component whose `[this+0x78]` (core) is non-null.
  Read `count` bones from `buffer` (must be 395 for the full skater, ReSkate `finger_skeleton`).
- Remote apply: after the original, write scale/rotation/position of each received bone into `buffer` (leave the `.w` lanes).
  Rule: engine thread only (the hook runs on it).

Confidence: `sûr` (function identity), `probable` (buffer layout, taken from the same game code), `à vérifier` (count / start virtual calls).
