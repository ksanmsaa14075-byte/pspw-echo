# multiplayer: skater animation component (vtable, factory, physics create, field map) — 1.29

- Reference: `addr::engine::skater_component_vtable` PC `0x6170410`; secondary vtables `skater_entities::skater_component_base_vtables`
  `{0x61705e8, 0x6170650}` (component +0x38 / +0x40); `skater_observer::component_create` PC `0xf8d730`
  ("Skater component create (component, ground check)").
- Tool: IDA 9.4 MCP. Offset `addr.h` = IDA ea - `0x400000`.

## Result — confidence `sûr` (identity), not validated on console

| Name | IDA ea | `addr.h` offset | First 16 bytes |
|---|---|---|---|
| `rs_skater_component_vtable` (`off_BC54DC8`) | `0xbc54dc8` | `0xb854dc8` | (data, 65 slots; the 2 words before it are 0, no RTTI) |
| secondary vtables | `0xbc54fe0` (+0x38), `0xbc55060` (+0x40) | `0xb854fe0`, `0xb855060` | (data) |
| `rs_skater_component_factory` (`sub_BC52F0`) | `0xbc52f0` | `0x7c52f0` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` |
| `rs_skater_component_create` (`sub_B99550`) | `0xb99550` | `0x799550` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` |
| `rs_skater_component_dtor` (`sub_B99220`) | `0xb99220` | `0x799220` | `55 48 89 e5 53 50 48 8d 05 9b bb 0b 0b 48 8d 15` |
| `rs_skater_anim_update` | `0xb9b6f0` | `0x79b6f0` | see `multiplayer_skater_anim_update.md` |

`rs_skater_component_create` 32 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec 48 02 00 00 4c 8b 25 c5 c4 6a 0b 49 8b 04 24 48`
(20 bytes before the first RIP-relative load). `rs_skater_component_factory` 32 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec c8 00 00 00 48 8b 05 25 07 68 0b 48 89 f3 c5 fc`.

## Evidence

- Factory `sub_BC52F0` (data slot `0xbc56d30`, a component class table): allocates **0xE0** bytes through the allocator vtable `+72`, builds the
  component and stores `[obj] = off_BC54DC8`, `[obj+0x38] = off_BC54FE0`, `[obj+0x40] = off_BC55060`: the same triple (+0, +0x38, +0x40) as PC
  (`skater_component_vtable` + the two `skater_component_base_vtables`). Component base layout visible there: `+0x10` byte slot index in the
  collection, `+0x18` collection pointer (`[collection + 32*idx + 24] &= ~0x80000`, `|= 0x100`), as PC (`ptr(ptr(component,0x18)) == entity`).
- The vtable has exactly 5 code xrefs: the factory and 4 destructor variants (`0xb99220`, `0xb992e0`, `0xb993b0`, `0xb99480`); the destructor
  releases the core `[this+0x78]` (`vtable+0x1a0` then `+0x148`) and the word `[this+0x70]`.
- `sub_B99550` references the string `"Spawn Skater Ground Check"` (`0xa48f55f`) and starts with `if ([a1+0x78] == 0 && globals...)`:
  creates the physics core when `[this+0x78]` is null (PC: `component_create`, core at `+0x70`). The holder `[a1+0xa8]` and
  `[a1+0xb0]` must be non-null.

## Field map PC -> PS4 (component)

| Field | PC | PS4 1.29 | Source of the PS4 value |
|---|---|---|---|
| slot index (byte) | `+0x10` | `+0x10` | factory, `sub_B9BAD0` |
| collection back-pointer | `+0x18` | `+0x18` | factory, `sub_B99220`, `sub_B9BAD0` (`[[this+0x18]]` = entity, `[entity+0x70]` = collection) |
| word (render/sound id) | `+0x68` | `+0x70` | `sub_B9B6F0`, `sub_B99220` |
| physics core | `+0x70` | `+0x78` | `sub_B9B6F0`, `sub_B99550`, `sub_B99220` |
| holder | `+0xa0` | `+0xa8` | `sub_B9B6F0`, `sub_B9B9F0` (`mov rax,[rdi+0xa8]; mov rax,[rax+0x78]`) |
| anim flag | `+0xd0` | `+0xd8` | `sub_B9B6F0`, setter at `0xb9bab0` (`mov [rdi+0xd8], sil`) |
| physics flag A (`physics_c7`) | `+0xc7` | `+0xcf` | `0xb9baef: cmp byte [rdi+0xcf],0` in the update at `0xb9bad0` |
| physics flag B (`physics_cb`) | `+0xcb` | `+0xd3` | **inferred** (+8 like all others), no reader found: `à vérifier` |

Not found: the PS4 `physics_c7_setter` / `physics_cb_setter` (search for stores to `[reg+0xcf]` / `[reg+0xd3]` in the component range found
none). They are plain byte stores on PC (`cb`), and a byte store plus a cache of `[comp+0x58]` (lookup of hash `0x7ec1bc59` through
`entity bus [+0x70]&~4 ->vtable+0x40`, PS4 code at `0xb9ba10`) for `c7`. For a remote skater ReSkate needs the flags set **before**
`initialize_placement` so that no physics core is created; writing the bytes directly is the fallback (`à vérifier`).

IDA note: `0xb9b9f0..0xb9bcdb` (getters, the `+0xd8` / `+0x98` setters, the `+0xcf` update `0xb9bad0`) is code that IDA did not make into
functions. I only added comments there (no function creation).

Confidence: `sûr` (vtable, factory, anim update, create), `probable` (`+0xcf`), `à vérifier` (`+0xd3`, the rest of the PC flags semantics).
