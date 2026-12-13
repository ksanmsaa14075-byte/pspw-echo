# Skater body contacts and the skeleton response (1.29): plugins' physics_step

Confidence: **`probable`** (IDA `eboot_129.i64`, 2026-12-13, never run on the console).
ReSkate: `Extension/Skater/skater_physics.cpp` (`read_step`, `read_contacts`, `read_offboard`, `read_motion`),
`no_bail.cpp` `skeleton_response`, `Build/20260929/skater_body.h`, `skater_state.h`, `no_bail.h` `bail_skeleton_contract` (PC `0x4777eb0`).

| site | offset (IDA - 0x400000) | first 16 bytes |
|---|---|---|
| `bail_skeleton` (IDA `rs_bail_skeleton` `0x8650520`) | `0x8250520` | `55 48 89 e5 41 57 41 56 53 48 81 ec 88 01 00 00` |

## Proof
- `rs_skater_core_step` (IDA `0x8630dc0`, PC `0x47da350`, core vtable slot 12) calls `rs_rig_process_contacts` (IDA `0x864d610`)
  at `0x86314bc` with `(rig = core->vtbl[0xe0](core), xmm0 = [context+0x17cc] dt, esi = 0)`, then ends with
  `movzx esi, sil; mov rdi, rax; ... jmp rs_bail_skeleton` (`0x8631653`, xmm0 = `[context+0x17cc]`): `(rig, bool wipeout, float dt)`,
  the PC `bail_skeleton_contract (rig, dt, wipeout)` in System V order. Its only caller.
- Prologue: `push rbp; mov rbp,rsp; push r15; push r14; push rbx; sub rsp,0x188` (16 bytes, no RIP use): the detour displaces exactly these.
- Contacts, same layout as PC: `rs_rig_process_contacts` loads `[[rig+0x2f10]+0x1040]`, clears `+0x280+i*4` and sets `+0x340+i`
  (touching, byte per body), `imul r14, rcx, 0x70`, writes the peaks at `+0x630`/`+0x634` (= `0x5e0 + 0x50/0x54`, `cmp edi,2; cmovz`
  ordinary or tracked), normals at `0x5e0/0x5f0`, slides at `0x600/0x610`, point `0x620`, the hit kind bytes `0x640..0x643`
  (vehicle, kind 11, kind 5, world) and `0x644` (board, kind 4).
- Physics state: `rs_skater_core_step` `0x86314da`: `mov rcx,[r14+3C0h]; mov esi,[rcx+1404h]; cmp esi,0C8h` (PC context+0x1414).
  504 is the offboard state on PS4 too (no_bail logs).
- Offboard flags: core vtable slot `+0xb0` (IDA `0xc793b0`) is `mov rax,[rdi+3B8h]; ret`. The three ragdoll substates
  (FollowRagdoll id 3, FollowAnimatedRagdoll 4, FollowSimulatedRagdoll 5; vtables IDA `0xc12c3a8`, `0xc12c400`, `0xc12c458`)
  each have, two slots after their update, a function (`0x8684b30`, `0x86809e0`, `0x8685da0`) that does `rax = [rdx+78h]`,
  `[rax+180h] = substate+0x143` (in the air, PC substate+0x150) and `mov word [rax+18Ch], 1` (ragdoll). The core's state copy
  (sub_862CC00 `0x862eb15`) reads `[[core+3B8h]+78h]+180h` into the context flags: the trick state is `[core+0x3b8]`, as PC.
- Velocity: board root body (holder `core+0x430` -> `+0x10` -> bodies) or skeleton body 23 (pelvis), `+0x70`, as noclip.
  Spin `+0x90`: sub_8623890 (IDA) zeroes a body's `+0x70` and `+0x90` (stride `0x130`) then `or byte [+0x60], 0x28`
  (flags 8 velocity, 0x20 spin), as PC `body_spin_offset`.

## Plugin
`src/features/skater/physics_steps.c` hooks `bail_skeleton` (key `physics_steps_hooks`), reads each step before the native
response as ReSkate's listeners, queues it (128 at most); `game_ps4.cpp` `take_physics_steps` hands them to the host
(`physics_step`, permission `events.physics`). Not done: poses, contact points and normals (`events.physics.geometry`), the
local-skater check (only the local skater has a physics core, `multiplayer_00_plan.md`), the level transition pause.
To check on console: Hall of Meat shows its card after a bail.
