# multiplayer: spawning / destroying a remote skater entity — 1.29 — SUPERSEDED by S1 (2026-10-20)

> **Superseded**: the functions were found after the S0 log, see `multiplayer_entity_create.md`, `multiplayer_entity_descriptor.md`, `multiplayer_entity_init.md`,
> `multiplayer_entity_destroy.md`, `multiplayer_entity_factory_chain.md`, `multiplayer_skater_flags.md`. Corrections: `descriptor_init` is `0x5f83d70` (the `0x5f83dc0` below is inside it);
> `release_reference` is `0x588e450` (`lock xadd [rdi+0x40]`, not `+0x90`); `create_entity` is `0x5f7d7b0`; the entity class `0xbd7be50` is proven.
> The text below is the pre-S1 state, kept for history.


- Reference (`Extension/Multiplayer/Remote/native_skater_spawn.cpp`, `create_actor`, `spawn`): `descriptor_init(desc, 0, parentBus, matrix)`
  (PC `0x2e90d90`, 0x190-byte descriptor), `desc+0x38 = 255`, `desc[0x151] = 0`, `desc+0x158 = creationList`,
  `create_entity(result, desc, blueprint, 0, 0)` (PC `0x2e93070`), `release_reference(result[1])` (PC `0x2b808d0`),
  `descriptor_destroy(desc+0x10)` (PC `0x4ca880`), `initialize_placement(entity, matrix, 0, 1)` (PC `0x2f7d670`),
  `physics_c7_setter` / byte `+0xcb`, `initialize_appearance`, destroy through `destroy_entity` (PC `0x2b689f0`).
  The blueprint comes from `find_source()`: `source_managers[partition*7 + kind]`, vector `+0xa0..+0xa8`, `ClientSkaterSource`
  (vtable `0x6084fa8`), `data+0xd0` blueprint named `Gameplay/Characters/CharacterBlueprint_Physics_Skater_RSP_CAS`.
- Tool: IDA 9.4 MCP. Offset `addr.h` = IDA ea - `0x400000`. Nothing here is renamed in IDA except where stated.

## What was searched and not found (statically)

| PC item | PS4 result |
|---|---|
| `create_entity` (PC `0x2e93070`) | not found. PC passes 5 args (5th on stack); PS4 SysV would take all in registers. |
| `descriptor_init` | not found as a standalone function; **inlined/cloned initializers** exist (below). |
| `release_reference` (`lock xadd [rcx+0x90]`) | no small function with `lock xadd [reg+0x90]` (the only two hits are inside the job-system function `sub_9420BE0`, unrelated): the refcount layout differs or it is inlined. |
| `destroy_entity` | inlined everywhere (`multiplayer_entity_transform.md`, formula + bus vtable `+0x20`). |
| `initialize_placement` (PC `0x2f7d670`) | not found. |
| `entity+0x628` component cache / callback | no store of a component pointer at `entity+0x620..0x640` in any small function. Cache offset or mechanism differs. |
| `ClientSkaterSource` vtable / `source_managers` / blueprint | not found (blueprint names live in EBX data, no string in the eboot). |
| skater entity vtable (`skater_entity_vtable`) | candidates only (below). |
| customization component getter / `set_customization_flag` / `recipe_copy` | not searched (see plan). |

Why: Clang inlines these, and the game data (EBX) names are not in the eboot, so there is no string anchor.

## Partial evidence (useful for the next attempt) — all `à vérifier`

1. **Descriptor initializers (code IDA did not turn into functions)**. Same field offsets as the PC 0x190 descriptor
   (`+0x140` parent bus, `+0x148..+0x168` zeroed, `+0x150` word, `+0x151` byte, `+0x170 = 0xffffffff`, `+0x38 = 0xff`, matrix halves at `+0x40/+0x60`):
   - `0x604dfa0..0x604e0ff` (`48 8b 3d 21 1c 9b 06 48 89 f0 48 8d 35 7f d0 6d 04 c5 f8 57 c0 ...`), vtable `off_BFE3048`, identity matrix
     (`ymmword_A6800B0/D0`), `rdx` = parent stored at `+0x140`, `rcx` stored at `+0x10`.
   - `0x5f83dc0..0x5f83ed7`, vtable `off_BD17E08`, also clears `+0x178`.
   - `0x8716207`, `0x8716497` (inside `sub_8716120`, `sub_87163B0`).
   These are the descriptor constructors inlined into spawn requests; the PC `descriptor_init(desc, id, parent, matrix)` with a matrix argument
   was not found.
2. **Entity classes with the same big layout** (all have `+0x178` = `rs_entity_set_world_transform`, secondary vtables at
   `+0x30, +0xb8, +0xc0, +0x138, +0x190, +0x1a0, +0x250, +0x370, +0x378, +0x3d0, +0x3d8`):
   - `off_BD7BE50` (`0xbd7be50`, 202 slots, size 2008 = `0x7d8`): destructor `sub_1F90E80`, factory/constructor-from-data `sub_1F9F620`
     (allocator, spawn data, ...), class table slot `0xbd7ddb8`, derives from the next one.
   - `off_BF7C500` (`0xbf7c500`, 201 slots): base constructor `sub_5A88710`, destructor `sub_5A89700`.
   `0xbd7be50` is the best skater-entity candidate (derived class, many properties, unique copy of the transform setter). **Not proven.**
3. **Spawn pipeline names** (profile scopes, functions in the engine job system, not the skater creation itself):
   `EntityCreate` / `EntityInit` in `sub_6095A60`, `sub_60A06A0`, `sub_609F5E0`; `SpawnerCreates` / `SpawnerCreate` in `sub_5C55FB0`
   (-> `sub_1B04120` "ControllablesCreate", server-side serialisation of spawned controllables: it writes the `Transform`), `SpawnerInits` /
   `SpawnerInit` in `sub_5C568E0`. `EntityCreatorType_Level/Spawner/Owner/Ghost` strings exist (`0xa6627b6..0xa662800`): the engine creates
   entities from ghost messages too.
4. Net message `SpawnLocalSkater(ClientNum)` (reflected struct at `qword_CA89710`, string `0xa591f03`): the server tells the client to spawn
   its skater; its handler is where `ClientSkaterSource` would be reached. Handler not located.
5. Component pointers do reach `rs_skater_component_factory` (`0xbc52f0`) when a skater entity is built; the factory is called through a class
   table (`0xbc56d30`), not by a direct call.

## Recommended way to resolve it: runtime probe (needs console test)

Hook (observe only) `rs_skater_component_factory` (`0xbc52f0`) and `rs_skater_component_create` (`0xb99550`), and log, during the level load
that spawns the local skater, the `rbp` chain (the PS4 functions here use `push rbp; mov rbp,rsp`, as the travel probe in
`travel_matchmaker_probe.md`), the entity (`[[component+0x18]]`), `[entity]`, `[entity+0x28]`, `[entity+0x40]`, `[entity+0x70]`, and the first
`0x80` bytes of `[entity+0x628 .. +0x640]` neighbourhood. Resolving the logged return addresses in IDA gives the creator
(`create_entity`, `initialize_placement`, the source's `create`) and the real skater entity vtable. No game function is called by this probe.

Confidence: `à vérifier` for everything on this page.
