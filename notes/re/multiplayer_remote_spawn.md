# multiplayer: spawning a remote skater the way the game spawns its own (S3/S4) — 1.29

- Reference: ReSkate `Extension/Multiplayer/Remote/native_skater_spawn.cpp` (`find_source`, `create_actor`, `spawn`, `initialize_appearance`,
  `remove_remote`, `destroy_reaches_code`) and `native_skater.cpp` (`animation_hook`, `apply_animation`, `write_bones`, `place_actor`).
  PC `addr::`: `skater_entities::initialize_placement` `0x2f7d670`, `engine::set_customization_flag`, `entities::source_apply_appearance`,
  `engine::destroy_entity` `0x2b689f0` (bus slot 3 `0x2b94c50`).
- Tool: IDA 9.4 MCP, `tools/ida/eboot_129.i64` (renames + comments only). Offset `addr.h` = IDA ea - `0x400000` (the console log shows the module at
  `0x400000` too: `vtable bc54dc8` = `0x400000 + 0xb854dc8`).
- **Nothing here is validated on console.**

## Result

| Name (IDA) | IDA ea | `addr.h` | Role | Confidence |
|---|---|---|---|---|
| `rs_skater_source_spawn` (`sub_1F2D150`) | `0x1f2d150` | — (template only, not called) | the game's ClientSkaterSource spawn: the model for ours | `sûr` (read) |
| `rs_skater_source_apply_appearance` (`sub_1F2CB10`) | `0x1f2cb10` | — | PC `source_apply_appearance` | `probable` |
| `rs_entity_place_notify` (`sub_6169260`) | `0x6169260` | site `entity_place_notify` `0x5d69260` | PC `0x142f79510` (tail of `initialize_placement`) `(entity, matrix64, 0, 1)` | `probable` |
| `rs_customization_flag_set` (`sub_8506080`) | `0x8506080` | site `customization_flag_set` `0x8106080` | PC `set_customization_flag` | `probable` |
| `rs_bus_destroy_entity` (`sub_59B2450`) | `0x59b2450` | — (called through the bus vtable at runtime) | PC bus slot 3 `0x2b94c50` | `probable` |
| `off_BF57830` (EntityInitData vtable) | `0xbf57830` | `ADDR_MP_ENTITY_INIT_DATA_VTABLE` `0xbb57830` | see `multiplayer_entity_init.md` | `sûr` |
| `dword_C9FFBE8` (u32 global, filled at runtime, `0xffffffff` in the image) | `0xc9ffbe8` | `ADDR_MP_CONTEXT_INIT_OFFSET` `0xc5ffbe8` | offset in the context of the InitData `+0x28` dword (also `desc+0x28`) | `probable` |
| `dword_CA24048` (u32 global, runtime, `lo \| hi << 16`) | `0xca24048` | `ADDR_MP_CUSTOMIZATION_TYPE_RANGE` `0xc624048` | type-id range of the customization component in an entity collection | `probable` |

Already in `addr.h` sites now (fiches `multiplayer_entity_create.md`, `multiplayer_entity_descriptor.md`, `multiplayer_entity_destroy.md`):
`entity_create` `0x5b7d7b0`, `entity_descriptor_init` `0x5b83d70`, `entity_descriptor_base_destroy` `0xe9ff40`, `bus_release` `0x548e450` (all `probable`, `bus_release` `sûr`).
All six functions are only **called** (`checked_function`, 32 bytes compared first), never hooked.

First 16 bytes (32 in `addr.h`):

- `rs_entity_place_notify` : `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` (32: `... 28 4c 8b 2d b8 c7 0d 06 41 89 ce 48 89 fb 48 85`)
- `rs_customization_flag_set` : `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` (32: `... 28 04 00 00 48 8b 1d 95 f9 d3 03 49 89 f1 49 89`)
- `rs_bus_destroy_entity` : `55 48 89 e5 41 57 41 56 41 54 53 48 83 ec 10 4c` (not in `addr.h`)

## Evidence: `rs_skater_source_spawn` (`sub_1F2D150`, decompiled), the PS4 `ClientSkaterSource`

Source object `a1`: `+0x30` parent bus (PC `source+0x30`), `+0x38` data (blueprint ref = `[data+0xd0] & ~4`, PC `data+0xd0`), `+0x60` id (`0xff`),
`+0x68` entity. In order:

1. new bus `sub_5897690(alloc, [[parent+8]+0x48], parent, ...)` (ctor: `+8` manager, `+0x10` parent bus);
2. descriptor built inline, same fields as `rs_entity_descriptor_init` (vtable `off_BD17E08`, `+0x10` bus, `+0x20` context, `+0x28` = `[ctx + dword_C9FFBE8]`,
   identity at `+0x40`, `+0x38` = source id);
3. `rs_entity_create(result, desc, {blueprint, 0, 0, [bus+8], 0, 0})`, `rs_bus_release(result[1])`;
4. **init pair** with EntityInitData `{off_BF57830, 0, 0, 0, 0, +0x28 = [E+0x20 context + dword_C9FFBE8], +0x2c = u16 1, +0x2e = 0, +0x30 = 0, +0x34 = 0}`:
   `if (!([E+0x28]&8)) { if (!([E+0x28]&0x40)) { vt[0x90]; vt[0xd0] } else vt[0xa8] }` (exactly PC `initialize_placement`: context dword, word 1);
5. `rs_entity_place_notify(E, &matrix, 0, 1)` (PC `jmp 0x142f79510(entity, transform, 0, 1)`): writes the world matrix
   (`[E+0x70] + 0x10 + (b9 + 2*b10)*0x20`), notifies `vt[0x120]` when placed, calls `vt[0x208]`, posts the placement event;
6. customization component = first collection entry whose u16 type is in `dword_CA24048`'s range, kept at `a1+0xb0`;
7. `rs_skater_source_apply_appearance(a1)`;
8. `[E+0x618]` = skater component (PC `+0x628`), then `byte [comp+0xcf] = 1` (= ReSkate's `c7`);
9. `rs_entity_descriptor_base_destroy(desc+0x10)`, `rs_bus_release(bus)`.

## Evidence: appearance (`sub_1F2CB10`, disassembly)

`cust = [a1+0xb0]`; `mov byte [cust+0x108],1`; `rax = [cust+0x118]; if (rax) rs_customization_flag_set(rax, &one, 1)` (PC passes `cust+0x120`,
PS4 passes the pointer stored there); `cmp [cust+0x12c],ecx; jz; mov byte [cust+0x102],1; mov [cust+0x12c],ecx; mov byte [cust+0x105],1`.
ReSkate writes PC `+0x110 = 1`, `+0x134 = 1` (mode), `+0x10a = 1`, `+0x10d = 1` and calls the flag on `+0x120`: every PC offset is PS4 + 8.
Mode 1 for a remote is ReSkate's value (`à vérifier` on PS4: the game reads it from data `+0xd8` or a property).

## Evidence: destroy (`sub_59B2450` = bus vtable `0xbf77a40` slot `+0x20`, logged on console for every game skater)

`(bus, entity, owner)`: if `[bus+0x28] == entity` (the bus's root entity) forwards to slot `+0x20` of `[bus+0x20]` (ReSkate's "parent"; the bus
ctor `sub_5897690` fills `+0x20` from `[[manager+0x48]+0xa8]`, its `+0x10` is the parent bus), else runs the entity's
teardown slot (`+0xa0`/`+0xb0`), unlinks it and sets `entity+0x28 |= 0x400` (the "destroyed" bit, `byte +0x29 & 4`), queued for deletion.
Same offsets as ReSkate's `destroy_reaches_code` (`bus+0x28`, `bus+0x20`), which is why the remote destroy checks both before calling.

## How OrbiSkate spawns (`src/features/multiplayer/pose_sync.c`, `spawn`)

Parent bus and `params` = those of the **local skater's** creation, seen by the `entity_create_core` probe hook (`pose_sync_note_creation`): in the log,
`desc +10` and `params bp 0 0 mgr 0 0` (`params[3]` non-zero is required: `sub_588B440` reads `[params[3]+0x48]`; ReSkate's PC `{blueprint,0,0,0,0,0}`
does not transpose). No new intermediate bus (ReSkate passes `source.parent` straight to the descriptor too); `rs_entity_create` makes the child bus.
Descriptor `+0x38 = 0xff`, `+0x158 = 0` (the game's own puppets, ReSkate). Then `cf = 1` (before the init pair, as ReSkate), init pair, place-notify,
appearance. Checks before and after (vtables, context, no owner `+0xf8`, no core `+0x78`, `d3 == 1`, `[E+0x28] & 8` after init).

## Not verified

- That the local skater's parent bus and `params[3]` work for a second skater (the game's puppets use a fresh bus; ours uses the parent directly).
- That the remote is visible at all (culling settings, `LiteSkater`, appearance mode 1).
- The appearance offsets `+0x102`/`+0x105` meanings (dirty flags by position only).
- That writing the bones after the native evaluation is enough for the renderer on PS4 (ReSkate: yes on PC).

Confidence: `probable` (structure read function by function from the game's own spawn); `à vérifier` for the parent-bus choice and the appearance mode.
