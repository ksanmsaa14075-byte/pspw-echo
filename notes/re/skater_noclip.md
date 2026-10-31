# Skater noclip: off-board flight (1.29)

Confidence: **`probable`** (IDA `eboot_129.i64`, re-read 2026-10-24, never run on the console).
ReSkate: `Extension/Skater/client_noclip.cpp` (`noclip_physics_update`, `noclip_apply_velocity`, `noclip_motion_target`),
`offboard_flight.cpp` (`offboard_flight_compatible`, `sync_offboard_flight_velocity`), `client_debug.cpp` (`debug_flight_tick`),
`free_flight.h` (`controller_flight_input`, `flight_velocity`); addresses in `Build/20260929/offboard_flight.h`,
`client_source_spawn.h` (`physics_update`, `skater_motion`), `no_bail.h` (`bail_core_vtable`).

## Sites (bytes checked before the hook; addr.h `ADDR_SITES`, 32 bytes each)

| site | IDA | offset (IDA - 0x400000) | first 16 bytes |
|---|---|---|---|
| `physics_update` (`rs_noclip_physics_update`, PC `0x47ddca0`) | `0x8630660` | `0x8230660` | `55 48 89 e5 41 56 53 48 89 fb 48 8b bf b0 03 00` |
| `offboard_ctor` (`rs_offboard_ctor`, PC `0x480fd40`) | `0x867d320` | `0x827d320` | `48 89 77 08 48 89 57 10 48 89 4f 18 48 8d 15 35` |
| `offboard_ground_vel` (in `rs_offboard_follow_ground_update`) | `0x868375a` | `0x828375a` | `c5 f8 10 43 10 c4 c1 78 58 85 10 09 00 00 b8 ff` |
| `offboard_slide_vel` (in `rs_offboard_follow_ground_slide_update`) | `0x86842f8` | `0x82842f8` | `c5 f8 10 43 10 c5 f8 58 80 10 09 00 00 c5 f8 11` |
| `offboard_falling_vel` (in `rs_offboard_falling_update`) | `0x867ec9e` | `0x827ec9e` | `c4 c1 7a 10 54 24 10 c5 e8 c6 c9 4c c5 e0 59 c0` |
| `load_screen_exit` (RimeLoadScreen exit, probe only, `notes/re/runtime_load_screen.md`) | `0x7e29210` | `0x7a29210` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` |

Hook: `physics_update` only, 17 displaced bytes `push rbp; mov rbp,rsp; push r14; push rbx; mov rbx,rdi; mov rdi,[rdi+0x3b0]`
(no RIP-relative operand). Before installing it, `hook_noclip` checks the four sites above and five vtable slots (below).
The sites `physics_core_step` (`0x822fd90`) and `skater_motion` (`0x82581d0`) of the earlier attempt are no longer used.

## Vtables (module offsets; relocated slots hold module offsets in the IDA database, `g_base + offset` at run time)

| object | vtable IDA | offset | slot | function (offset) |
|---|---|---|---|---|
| skater physics core (PC `bail_core_vtable`) | `off_C12AB38` | `0xbd2ab38` | `+0x50` (PC `+0x58`) | `physics_update` `0x8230660` |
| off-board owner (PC `offboard_flight_vtable`) | `off_C12B368` | `0xbd2b368` | `+0x18` | `0x827db00` |
| FollowGround | `off_C12C268` | `0xbd2c268` | `+0x18` | `0x8282bd0` |
| FollowGroundSlide | `off_C12C2B8` | `0xbd2c2b8` | `+0x18` | `0x8284030` |
| Falling | `off_C12B3F0` | `0xbd2b3f0` | `+0x18` | `0x827e930` |
| skeleton rig physics "Skeleton" (PC `rig_physics_vtable`) | `off_C12ACB0` | `0xbd2acb0` | - | compared only |

## Proof

- **physics_update** `0x8630660`: `rbx = core`, calls `[core+0x3b0]->vtable[+0x18]` (the active movement controller), then
  `[[core+0x3c0]+0x17cc]` (dt, PC `+0x17ec`) is added to `core+0x1a0`. It is in the core vtable `off_C12AB38` at `+0x50`.
- **Core layout**, `rs_skater_physics_core_ctor`: stores vtable `off_C12AB38` (`0x86268d5`), `[rbx+0x3c0] = context` (`0x862723e`),
  `[rbx+0x438] = rig` (`0x8628531`), then `rsi=[rbx+0x3c0]; rdx=[rbx+0x430]; rcx=[rbx+0x438]; call rs_offboard_ctor;
  [rbx+0x3a8] = owner` (`0x862a421..0x862a459`), and `[rbx+0x3b0]` = the active controller (`0x862a546`). Same offsets as PC
  (`0x3c0`, `0x430`, `0x438`, `0x3b0`), with the owner kept at `+0x3a8`.
- **Off-board owner** `rs_offboard_ctor`: `+0x08` context, `+0x10` board wrapper, `+0x18` rig, vtable `off_C12B368`,
  `+0x48` = `+0x50` = `this+0x60` (active substate = FollowGround), embedded substates at `+0x60` (`off_C12C268`),
  `+0x1c0` (`off_C12C2B8`), `+0x5b0` (`off_C12B3F0`) - PC offsets `0x60`, `0x1c0`, `0x5b0` - and two more at `+0x310`
  (`off_C12C308`), `+0x460` (`off_C12C358`) not touched.
- **Substate velocity** `+0x10`: each update is `update(substate rdi, owner rsi)` with `rbx`/`r12 = rdi`.
  Ground `0x868375a`: `vmovups xmm0,[rbx+0x10]; vaddps xmm0,[r13+0x910]; vmovups [rbx+0x10],xmm0` (PC: += context+0x910).
  Slide `0x86842f8`: the same with `[rax+0x910]`. Falling `0x867ec9e`: `[r12+0x10]` += acceleration * dt.
  Ground and slide build the motion target from `dt * [rbx+0x10]` (`0x86834c3`, `0x8684418`) and write it to `rig+0x4720`.
- **skater_motion inlined**: `rs_skater_motion` (`0x86581d0`, PC `0x4776a80`) has one caller (`sub_8677420`); the off-board
  substates write `rig+0x4720..0x475f` themselves (`0x8683500`, `0x868446a`, `0x8680009`), then call its tail `sub_8654750`
  (see "Motion target apply" below, 2026-10-27: that tail is now the hook point).
- **Rig**: `sub_864A250(rig, core)` (only caller the core ctor) stores `[rbx+0x4630] = rsi` (core). `sub_864AE80` creates the
  skeleton physics (`rs_skeleton_physics_ctor`, vtable `off_C12ACB0`, name "Skeleton") and stores it at `rig+0x2f10`.
  Motion target 4x4 at `rig+0x4720` (`rs_skater_motion` copies 64 bytes there), translation row at `+0x4750`.
- **Bodies**: `rs_skeleton_physics_ctor` `0x865eeb8..0x865efff`: `dword [array] = 0x1a` (26), stride `0x130`, owner
  `[array + n*0x130 + 0x10] = physics`, `[physics+0x20] = array`. Native velocity writer in `rs_skater_motion` `0x865851b`:
  `vmovups [body+0x70], xmm0; or byte [body+0x60], 8` - same as PC (`+0x70` XYZ, dirty bit 8 at `+0x60`). The plugin writes
  bodies 1..23 (ReSkate's 9..31 of its board+rig list) and keeps the fourth lane.
- **Facing** (boost only): the rig target's row 2 (`m[8]`, `m[10]`) as the skater's forward, as ReSkate's `no_bail.cpp`
  `atan2(m[8], m[10])` heading of the skater transform.

## Flight (as ReSkate)

- `noclip_tick` (client tick, game thread): while armed, `rs_view_pose` (freecam.c: view manager `get_transform`, rows
  right / up / backward, `notes/re/skater_freecam.md`) and the pad give ReSkate's `flight_velocity`: left stick along the view
  (radial deadzone 7849/32767), R2 - L2 up, L3 x4, speed 0.6..1500 m/s. Menu open or freecam active: an idle request (hover).
  The request is valid 250 ms (ReSkate `GetTickCount64() + 250`); stale, the hook forwards untouched.
- Hook, flying and `[core+0x3b0] == [core+0x3a8]` (off-board): before the original, the active FollowGround / Slide / Falling
  velocity = request + altitude correction; after it, ReSkate's altitude hold (`(alt - height) * 12`, clamped +-8 m/s, alt kept
  within 3 m of the target height), then the substate velocity and bodies 1..23. Riding: nothing (status "hop off").
- No Bail: `rs_noclip_flying()` makes the selector refuse WipeoutGround (300), ReSkate's flight lease of `update_no_bail`.
- Not armed and no boost pending, the hook only counts the call and forwards: `noclip_hooks` is on by default.

## Differences / not ported

- Riding: board bodies flown since 2026-10-24 (section below).
- ReSkate's skater identity checks (player binding, component `+0x628`, teleport byte `+0x7e0`) are not ported: the flight
  follows the first core that passes the layout checks, again after it has not been seen for a second. Fine offline.
- Ragdoll states (FollowRagdoll and the two others, PC `offboard_ragdoll_states`) are not identified; in them only the bodies
  get the flight velocity (substate shown as "other").
- `noclip` is no longer a config key: the switch is off at every boot.

## Riding (board flight, 2026-10-24)

ReSkate flies the board too: while riding, `noclip_apply_velocity` writes the flight velocity to the 9 board bodies (0..8) and the
skeleton bodies 1..23, with the altitude hold on the board's root body height (`board_parts + 0x54`).

- Board physics: PC `[core+0x430]+0x18`; PS4 `[core+0x430]+0x10`. Proof: `rs_board_respawn_upright` (IDA `0x86378d0`) does
  `rbx=[a1+0x430]; r14=[rbx+0x10]; rax=[r14+0x20]` and reads the body transform at `rax+0x9a0` (body 8 + 0x20), as the Dark Pop note.
- Bodies at board physics `+0x20`, count 9, each owner at `+0x10` = board physics: checked at runtime before any write (no vtable
  check: the PS4 board physics vtable is not identified; the plugin logs it once, `noclip: board physics ... (vtable +0x...)`).
- Body transform at `+0x20` (row 3 = position), so the height is at `+0x54`, as PC.

Confidence: `probable` (structure from IDA and a runtime ownership check; not tested on console).

## physics_update is inlined on PS4 (2026-10-24, console log: 0 hook calls)

The console log showed `physics calls 0`: the detour on `physics_update` (IDA `0x8630660`) never ran. The game builds a derived core
(`sub_C16D10` calls `rs_skater_physics_core_ctor`, then stores vtable `off_BC58C20`, module `0xb858c20`; its slot `+0x50` still holds
`0x8230660`), and its update `sub_C27530` inlines physics_update: `sub_862FD90(core); sub_8630440(core); ...;
[core+0x3b0]->vt+0x10; [core+0x3b0]->vt+0x18` (the movement update), then the body writes, the dt accumulation into `core+0x1a0`, then
`sub_8630740(core)`.

Noclip now hooks:
| Site | IDA | Module | 16 first bytes | Displaced |
|---|---|---|---|---|
| `core_physics_pre` (choose-state step, runs `rs_choose_physics_state`) | `0x8630440` | `0x8230440` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` | 17 (no RIP use; the stack guard load is at +0x11) |
| `core_physics_post` (calls `[core+0x3b0]->vt+0x20`) | `0x8630740` | `0x8230740` | `55 48 89 e5 53 50 48 89 fb 48 8b bf b0 03 00 00` | 16 |

Callers: `0x8630440` from `sub_C27530` and `sub_86303E0`; `0x8630740` only from `sub_C27530` (the post hook only acts on the core the
pre hook saw this tick). `resolve()` accepts the base and the derived core vtables. Confidence: `probable`.

## Motion target apply: ReSkate's skater_motion override (2026-10-27)

Console log before this change: in an unidentified substate (status 4) the skater was launched upward at ~58 m/s (y 200 -> 366)
while the request was (0,-8,0); on the ground the flight followed the ground. Cause: only body / substate velocities were written,
the native target (ground follow, depenetration, spring drive) stayed in charge. ReSkate replaces the target translation inside
`skater_motion` with root + velocity * dt (`noclip_motion_target`).

| Site | IDA | Module | 16 first bytes | Displaced |
|---|---|---|---|---|
| `skater_motion_apply` (`sub_8654750(rig)`) | `0x8654750` | `0x8254750` | `48 8b 07 c5 f8 10 87 50 47 00 00 c5 f8 5c 87 70` | 19: `mov rax,[rdi]; vmovups xmm0,[rdi+0x4750]; vsubps xmm0,xmm0,[rdi+0x5870]` (no RIP use; no xref into bytes 1..18) |

Proof (IDA `eboot_129.i64`):
- `sub_8654750`: `rax=[rig]` (context), `rig+0x5860 = (rig+0x4750 - rig+0x5870) / [ctx+0x17cc]` (linear velocity of the target),
  `rig+0x5870 = rig+0x4750` (last applied translation), angular part from the rotation rows `+0x4720..+0x4740` into
  `+0x5880/+0x5890`, then tail call `sub_86549F0(rig)` (the drive). It is PC `skater_motion` without the target copy.
- 10 callers, each right after writing the target `+0x4720..0x475f`, the inverse rows `+0x4760..0x479f` and `+0x4920..0x495f`:
  FollowGround `0x86835b2`, Slide `0x8684517`, Falling `0x86800b0`, state +0x310 (`off_C12C308` slot +0x18 = `sub_8681E40`)
  `0x8682556`, state +0x460 (`off_C12C358` -> `sub_8688150`) `0x8688cf7`, three more substate updates in vtables `0xc12c400`,
  `0xc12c3a8`, `0xc12c458` (`sub_8680B10` `0x868159d`, `sub_8684C60` `0x868578a`, `sub_8685ED0` `0x8687b5d`; probably the ragdoll
  trio of PC `offboard_ragdoll_states`, not proven), `sub_8696D20` `0x8696f0d` (vtable `0xc12c158`), `sub_8636680` `0x863758f` (core reset).
  `rs_skater_motion` (`0x86581d0`) inlines the same tail (`call sub_86549F0` at `0x8658a7c`) and is not covered.
- Inverse translation row, FollowGround `0x8683541..0x8683597`: `rig+0x4790 = -(t.x*row[0x4760] + t.y*row[0x4770] + t.z*row[0x4780])`;
  the hook rebuilds it after changing the translation.
- **Root** (ReSkate `bodies.root`, the entity position): Falling builds its target translation from
  `([ctx+0x9c0] & 1) ? ctx+0x7c0 : ctx+0x8e0` (`0x867ea23..0x867eae4`: `rsi=ctx+0x20, rdx=ctx+0x140, test dil,1; cmovz rsi,rdx;
  [rsi+0x7a0]`); FollowGround uses `ctx+0x8e0`, or with bit 0 set `ctx+0x7c0`/`+0x830` by bit 28 (`0x8682cf5..0x8682d41`);
  `sub_8696D20` uses bit 0 ? `+0x830` : `+0x7c0`. The plugin takes Falling's read. **Weak point**: the meaning of these offsets is not
  understood; a root over 3 m from `rig+0x5870` is refused and the last applied target anchors instead (logged once a second).

Hook behaviour (`motion_apply_hook`): only for the rig of the core the pre hook saw this tick, flying, dt > 0, still off-board:
translation = root + request * dt (w kept), inverse row rebuilt, the active Ground/Slide/Falling velocity (+0x10) = request
(ReSkate `sync_offboard_flight_velocity`; the pre-update write is gone). After the update the skeleton bodies 1..23 get the request
plus the altitude hold, now on the root height. Riding is unchanged (board bodies 0..8 + skeleton, altitude on board body 0).
Status substate: 5 = +0x310, 6 = +0x460, 4 = other.

Confidence: `probable` (IDA only, not tested on console). Log lines to check: `noclip: motion target overridden: root (...) last
target (...)` (root and last target should be within centimetres) and the periodic `noclip: step ... root (...) ... motion overrides N`.

## Revert Boost (cfg `revert_boost`, ReSkate `trainer_revert_boost` + `track_spin`) — `à vérifier`

No new address: it runs in the two physics hooks above and uses `resolve()`'s bodies. The state comes from the No Bail selector hook
(`rs_revert_boost_note_state`, matched to the core by selector `+8` = core `+0x3c0`, both the physics context); the selector runs
inside `core_physics_pre`'s stub, so after the stub the pre hook sees this step's choice. Air = 200..299 (ReSkate) plus 4xx;
a landing counts as riding in 100..199.
- Skater heading: the rig target's forward row (`rig+0x4720` `m[8]`, `m[10]`), as the boost's facing. **Not proven**: that the
  target is rewritten every step while riding (`rs_skater_motion` copies it, the anim update reads it every PreSim; not traced).
- Board heading: board body 0's forward row (`ADDR_BODY_TRANSFORM` `+0x20`, row 2 at `+0x40`), rows checked unit length as ReSkate.
- Boost: XZ of board bodies 0..8 and skeleton bodies 1..23 scaled by `(speed + added) / speed`, speed from board body 0, bit 8.
Log: `revert_boost: <ReSkate outcome> (spin, board offset, board rotation, speed, added, air ms, last air -> landed state)`, 200 lines.
