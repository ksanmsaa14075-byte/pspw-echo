# multiplayer: entity creation from a blueprint (`create_entity`) — 1.29

- Reference: `addr::skater_entities::create_entity` PC `0x2e93070` (prefix `40 53 48 83 ec 50 48 8b 84 24 80 00 00 00`).
  PC is a thin wrapper: it packs `{blueprint(r8), 0(rcx), r9, arg5, 0, 0u32}` on the stack (6 slots, `0x30` bytes) and calls `0x2e930c0`
  (`result, desc, params`), which calls `0x2b66220` (look up the owner), `0x2b7e7f0` (find/create the child bus, = `create_bus`),
  `acquire_bus` `0x2b7e530` (`lock add [bus+0x40]`), then **`0x2e94d70`** (the real creator, `result, desc, params, bus, arg5`)
  and `release_reference` `0x2b808d0`.
- Tool: IDA 9.4 MCP, `tools/ida/eboot_129.i64` (read-only + rename/comment). Offset `addr.h` = IDA ea - `0x400000`.
- Nothing here is validated on console. Levels: `sûr` / `probable` / `à vérifier` / `validé console`.

## Result

| Name (IDA) | IDA ea | `addr.h` offset | PC counterpart | Safe prologue bytes | Confidence |
|---|---|---|---|---|---|
| `rs_entity_create` (`sub_5F7D7B0`) | `0x5f7d7b0` | `0x5b7d7b0` | `create_entity` `0x2e93070` + `0x2e930c0` | 17 | `probable` |
| `rs_entity_create_core` (`sub_5F831D0`) | `0x5f831d0` | `0x5b831d0` | `0x2e94d70` (inner creator) | 20 | `probable` |
| `rs_blueprint_node_instantiate` (`sub_5F7D590`) | `0x5f7d590` | `0x5b7d590` | none (PS4 caller that builds `params` from a blueprint node) | 17 | `probable` |

First 16 / 32 bytes:

- `rs_entity_create` : `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` / `... 68 4c 8b 25 68 82 2c 06 49 89 f6 49 89 d5 48 89`.
  Full 32: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 68 4c 8b 25 68 82 2c 06 49 89 f6 49 89 d5 48 89`.
  The 17th byte starts `mov r12,[rip+..]`: **17 bytes** (`push rbp; mov rbp,rsp; push r15,r14,r13,r12,rbx; sub rsp,0x68`) are RIP-free.
- `rs_entity_create_core` : `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` ; 32: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec 08 03 00 00 48 8b 05 45 28 2c 06 48 89 b5 f0 fc`.
  **20 bytes** RIP-free (`sub rsp,0x308` is 7 bytes); byte 20 starts the stack-protector `mov rax,[rip+..]`.
- `rs_blueprint_node_instantiate` : 32: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 68 48 8b 05 88 84 2c 06 48 89 bd 78 ff ff ff 49`; 17 bytes RIP-free.

## Signatures (SysV)

```
// rdi = result[3] (out): {entity, bus (ref held, +0x40 refcount), extra}
// rsi = desc (0x190 bytes, built by rs_entity_descriptor_init)
// rdx = params[6]   (0x30 bytes, see below)
u64* rs_entity_create(u64 result[3], void* desc, const u64 params[6]);                       // 0x5f7d7b0

// as above plus rcx = bus (already ref-counted by the caller), r8 = _DWORD* a5 = *(params[0]+8) (type/asset header)
u64* rs_entity_create_core(u64 result[3], void* desc, const u64 params[6], void* bus, u32* a5); // 0x5f831d0
```

`params` (normalised copy of PC's `{blueprint, 0, r9, arg5, 0, 0u32}`): `[0]` = blueprint reference object (asset holder; `[0]+8` is the
type pointer passed as `a5`), `[1]` = second reference (when both `[0]` and `[1]` are non-zero `rs_entity_create` resolves them with
`sub_89A8BC0`), `[2]`, `[3]` (parent manager when built by `rs_blueprint_node_instantiate`), `[4]` = 0, `[5]` = u32 0.
**ReSkate passes `{blueprint,0,0,0,0,0}`; whether that is enough on PS4 is `à vérifier`: the safest is to copy the six values the game itself
passes (probe below).**

## Evidence

- `rs_entity_create` : copies `params` to the stack (the same `[0],[1]` resolution as PC `0x144940de0`), calls `sub_5941B80` (owner lookup,
  uses `params[3..5]` and `desc+0x158`, the creation list, as PC `0x2b66220` uses `[rdi+0x158]`), `sub_588B440(owner, desc[+0x10], params[2], params[0], a5, byte desc[+0x34])` (find/create the child
  bus under the descriptor's parent bus: PC `0x2b7e7f0`), `lock inc [bus+0x40]` (= `acquire_bus`),
  `rs_entity_create_core(result, desc, params, bus, a5)`, then `rs_bus_release(bus)`. If no bus is found it calls the core with bus 0.
  Same order as PC `0x2e930c0`.
- `rs_entity_create_core` : sets `result[0] = 0; result[1] = bus (+0x40 refcount inc); result[2] = 0` (then `result[0] = entity`, `result[2]` = value from the clone), clones the descriptor
  (`sub_17C61B0` + the 32 bytes at `desc+0x140`), fixes the clone vtable to `off_BD17E08`, overwrites the clone's `+0x140` with
  `*(blueprint+104) & ~4`, then `result[0] = sub_59426E0(clone, scope)` (`rs_entity_instantiate_data`). PC `0x2e94d70` does exactly this
  (`call 0x142f7d360` clone, vtable `0x14625b7f8`, `[r13+0x68]&~4`, `call 0x142b680e0`). The entity is created **synchronously**.
- Result: `result[0]` = entity (vtable `0xbd7be50` for the skater blueprint, see `multiplayer_entity_factory_chain.md`), `result[1]` = the
  retained bus that ReSkate releases with `release_reference` (`rs_bus_release`).
- Callers of `rs_entity_create`: `sub_17C11D0`, `sub_19F33F0`, `sub_1F28AB0`, `sub_1F2D150`, `sub_1F99A30`, `sub_1F9A650`, `sub_20836F0`,
  `sub_25551F0`, `sub_37C3280`, `rs_blueprint_node_instantiate`, `sub_5F7EAB0`: gameplay code that spawns blueprint children.
  Sibling wrappers with an explicit bus (`sub_5F8E8B0`, `sub_9DB7F70`, data vtable entries) also end in `rs_entity_create_core`.
- The ReSkate call needs the **blueprint** (`CharacterBlueprint_Physics_Skater_RSP_CAS`) and the **parent bus** (`source.parent`).
  Neither is findable statically (EBX name not in the eboot): capture them (see below).

## Capture of the arguments (cheapest probe)

Hook `rs_entity_create_core` (20 safe bytes), observe only. When the returned `result[0]` has vtable `base+0xbd7be50` (skater), log once:
`desc[0x10]` (parent bus), `desc[0x20]` (context), `desc[0x38]`, `desc[0x140]`, `desc[0x150..0x158]`, `desc[0x158]`, the 64 bytes at `desc+0x40`;
the six `params` qwords + `[params[0]+8]`; `bus` (rcx), `a5` (r8); `result[1]`; the vtable of `[bus+8]` and its slot `+0x20`; the rbp chain.
That gives the blueprint reference and the parent bus the game uses for its own skaters, which is all the S3 spawn needs.

Confidence: `probable` (structure matches PC function by function; the argument contract is not yet confirmed on console).
