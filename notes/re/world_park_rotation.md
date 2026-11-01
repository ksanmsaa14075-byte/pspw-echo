# World: rotating parks (park manager and zone/park notification, 1.29) — confidence `validé console` (2026-11-01: `Random layouts sent`, lots streetpark9 / streetpark1 / streetpark1)

- Reference: `Extension/World/local_park_rotation.cpp` (`park_owner_ready`, `update_park_rotation`, `start_park_rotation`),
  `Engine/Game/World/park_rotation.h` (lots, families, `park_native_name`), `park_randomization.h` (`random_park_choices`,
  `ParkLaunchRandomization`), `Engine/Game/Build/20260929/park_rotation.h` (`sites[0..2]`, `manager`, `manager_vtable`,
  `context_offset`).
- Plugin: `src/features/world/park_rotation.c` (`park_randomize=0` by default), from the client tick.
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`); PC `Skate.exe` with `objdump`.

## How it was found

The PC notification `0x140888a70` fires the event descriptor `0x147213258`, registered by a static initializer from the
type info `0x147ef98c0`. That type info carries a 16-byte GUID `93 c4 c6 a2 70 6f 64 07 e5 c4 d5 f2 4d 14 ce 1a`
(and the hash `0x6fe8a49a` before it). The same bytes occur once in the eboot, at `0xc5567b8` (type info `0xc5567b0`,
same hash). Its only code xref (`0x2a51629`, a static initializer) stores it in the descriptor `0xca4ee20`, whose only
other users are `0x25e0b30`, the PS4 notification.

## Addresses

| Item | IDA ea | `addr.h` | Evidence |
|---|---|---|---|
| `rs_park_notify` | `0x25e0b30` | site `park_notify` `0x21e0b30` | PC `sites[2]` `0x888a70`: same body. context = `a1 + [rs_park_context_offset]`, taken only if `context+0x28 != 0` (no null check after, as on PC); copies the two strings (16-byte SSO, heap when byte `+0xf` is negative); fires `rs_park_event_descriptor` on `[context+0x20]`, then the debug listener with `[context+0x18]`. **PS4 difference**: the caller passes `*(manager+8)` (`mov rdi, [r15+8]` at `0x25df4ad` and `0x25e0123`), PC passes the manager and adds 8 inside |
| `rs_park_manager_tick` | `0x25deb00` | — (not used) | PC `sites[0]` `0x88a2e0`: same flags `+0x40,+0x41,+0x43,+0x42`, then the `(manager, 0)` call (`sub_25DEF80`, PC `0x140887510`), then `+0x40 = 0`. Called from `0x27448c1` with `rdi = [rs_park_manager]` |
| `rs_park_manager` | `0xca308d0` | `ADDR_PARK_MANAGER` `0xc6308d0` | PC `0x71f8878`: the pointer the tick is called with (`0x27448a3`); set at `0x274a4ed` right after the inlined constructor, cleared at `0x274be49` |
| `rs_park_manager_vtable` | `0xbdafb30` | `ADDR_PARK_MANAGER_VTABLE` `0xb9afb30` | PC `0x60e0370`: stored at `[manager]` by the inlined constructor (`0x274a48c`/`0x274a4bd`), which also writes `+0x40 = 0`, `+0x44 = 0` and zeroes `+0x48..+0x97`, as PC `0x140880290` |
| `rs_park_context_offset` | `0xce45aa8` | `ADDR_PARK_CONTEXT_OFFSET` `0xca45aa8` | PC `0x77dd848`: u32, static init `0x8d8ac22` writes `-1` then registers it with `0x800000030` (size `0x30`, align 8), as PC `0x1401cee14`. Read by the notification |

First 16 bytes of `park_notify`: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` (called, not hooked; the site holds 32).

Manager fields used, from the tick: `+0x42` ready byte (`a1[66]`, PC `+0x42`), `+8` reference. Context `+0x28` live byte.

## Not checked (à vérifier)

- The layout counts per lot and family (`construction` 8/4/4/9, `historic` 10/5/7/6, `financial` 8/4/7/6) come from PC
  0.32.2; the names are bundle data, absent from the eboot. A layout missing on PS4 leaves its lot empty after the clear.
- Calling the notification from the client tick instead of from the park manager's tick (ReSkate): both are on the game
  thread.
