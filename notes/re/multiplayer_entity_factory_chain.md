# multiplayer: entity + component factory chain (walk of the logged callers) — 1.29

- Reference: ReSkate `native_skater_spawn.cpp` (`create_actor`, `spawn`); logged chain of the S0 probe (`mp probe` lines in `orbiskate.log`).
- Tool: IDA 9.4 MCP. Offset `addr.h` = IDA ea - `0x400000`.

## Logged facts (read in `orbiskate.log`, `validé console`)

- `[+59867 ms] mp probe: skater_component_factory args c82df30 7eeaecfa0 d04184d64812ab6, callers (IDA): 0x0 0x592c7fe 0x592a321 0x601ac9a 0x592c7fe 0x592c584`
  followed by `mp probe:   returned 1023a88c00 vtable bc54dc8`.
- Every entity of the 7 components has vtable `bd7be50` (`entity vtable bd7be50 (IDA 0xbd7be50) ... count 39 first 39 extra 5`).
- Components #2..#7 are created in pairs at `+86183`, `+111772`, `+117454 ms` (menu / hub time, root matrix `1.000 -69.990 -5.250`, `cf 1 d3 1`),
  component #1 at `+59887 ms` has `cf 0 d3 1` and a root at `627.144 199.019 1062.782`. The game therefore **spawns plain skater entities without physics on its own**
  through this very chain (the creation path ReSkate reuses).
- `skater_component_create` ("create core") runs every ~44 ms for #1 with `core before 0 / core after 0` (the create bails because `d3` is set, see `multiplayer_skater_flags.md`).

## The chain (the five logged return addresses, innermost first)

| Logged return | Function (IDA) | Role |
|---|---|---|
| `0x592c7fe` | `rs_entity_component_create` (`sub_592C730`, `0x592c730`, `addr.h` `0x552c730`) | creates one component of a component-class list: clones the creation context (`vtable +16`), sets `ctx[+0x140] = class`, calls the class factory (`rs_skater_component_factory`, virtual `**v27`) |
| `0x592a321` | `rs_entity_component_children_create` (`sub_592A200`) | loops `rs_entity_component_create` over `class[+96]` children, indexing them in the entity's component collection (`+0x20*idx`) |
| `0x601ac9a` | `rs_component_composite_factory_601ab00` (`sub_601AB00`, a class factory in data slots `0xbfdf0e0`, `0xdca8480`) | allocates a composite component (vtables `off_BFDCD90`, `off_BFDCF88`) and creates its children with `sub_592A200`. Not the skater component |
| `0x592c7fe` (2nd) | `rs_entity_component_create` again | the composite is itself one component of the entity |
| `0x592c584` | `rs_entity_type_create` (`sub_592C3A0`, `0x592c3a0`, `addr.h` `0x552c3a0`) | **allocates the entity and instantiates all of its components** (`vtable[+88]` = ctor of the entity class, then loops `rs_entity_component_create` over `blueprint[+96]` and an optional second list); it is entry `+0x88` of the *entity type object* |
| `0x0` | (frame without `rbp`: the caller reached `rs_entity_type_create` by a virtual call) | |

`rs_entity_type_create` is a slot (`+0x88`) of ~75 type-object vtables (`0xbc56c00`, `0xbd7dde8`, ...). The skater one is the singleton `qword_CA25340`
(IDA `rs_skater_entity_type_singleton`, `addr.h` `0xc625340`, vtable `off_BD7DD60`): its slot `+0x58` is the entity constructor `rs_skater_entity_ctor`
(`sub_1F9F620`, `0x1f9f620`, `addr.h` `0x1b9f620`), which writes the live skater vtable `off_BD7BE50` (`0xbd7be50`) and size 2008 (`0x7d8`). This **proves**
the entity class `0xbd7be50` is built by the skater type object, so the earlier "candidate" is now `sûr` for "the class of the logged entities";
that it is the *player* class and not also AI/preview (the logged 7 are all the same class) stays as is.

Who calls `rs_entity_type_create`: `rs_entity_instantiate_data` (`sub_59426E0`, `0x59426e0`, `addr.h` `0x55426e0`) does
`creator = data->vtable[72](data, ctx[40]); creator->vtable[8](creator, ctx)` and the type object's slot `+8` (`sub_1F9F550`) checks the context flag
and tail-calls its `+0x88` = `rs_entity_type_create`. `rs_entity_instantiate_data` is called by `rs_entity_create_core` (the creator of
`multiplayer_entity_create.md`). The scheduler path (`sub_6094350`, `sub_6094480` -> `sub_6095A60`, profile scopes `"EntityCreate"` / `"EntityInit"`) is a second,
queued way to drive `+0x88`/`+0x98` of the same type objects; not needed for a direct spawn.

## The `skater_component_create` chain (logged `0xb9ad11 0x6167849 0x6169a48 0x1afb00c 0x59c46f5`)

| Logged return | Function | Role |
|---|---|---|
| `0xb9ad11` | `sub_B9A980` (component per-tick, 0x2c-size, reads `cf`/`d3` flags) | calls `rs_skater_component_create` |
| `0x6167849` | `sub_6167190` | per-entity component update loop (0xb6c0 stack, iterates the collection) |
| `0x6169a48` | `sub_6169930` | entity update, copies a 0xb60 state block |
| `0x1afb00c` | `sub_1AFAF60` | job callback (switch on job type) |
| `0x59c46f5` | `sub_59C4620` | job-system worker, profile scope `"GameSimulation"` |

So `skater_component_create` is **just the per-tick simulation of every skater component**, not a spawn path: it tries to build the physics core each tick and bails while
`d3 != 0`. The remote skater must keep `d3 = 1` (the factory default) and the tick leaves it alone.

## How a new skater is requested (summary)

1. Gameplay code (callers listed in `multiplayer_entity_create.md`) builds a descriptor (`rs_entity_descriptor_init`) around a parent bus and a blueprint reference.
2. `rs_entity_create` -> `rs_entity_create_core` -> `rs_entity_instantiate_data` -> skater type singleton `+8` -> `rs_entity_type_create` -> ctor + components.
3. The entity is initialised by the init pair (`multiplayer_entity_init.md`) when the level/creation list is initialised.

Confidence: `sûr` for the chain and the entity class / component ownership (decompiled, offsets checked), `probable` for the roles of `0x6167190`..`0x59c4620`
(only skimmed).
