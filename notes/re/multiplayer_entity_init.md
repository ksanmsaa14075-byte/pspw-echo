# multiplayer: entity initialisation after creation (`initialize_placement`) — 1.29

- Reference: `addr::skater_entities::initialize_placement` PC `0x2f7d670` `(entity, transform, 0, 1)` (prefix `4c 8b dc 53 55 56 57 48 83 ec 68 f6 41 28 08`).
  PC body (read with objdump on `Skate.exe`): `if (!(byte [entity+0x28] & 8)) { build an EntityInitData on the stack (vtable 0x146082250,
  dword +0x28 from 0x1418b0ee0(entity->context), word +0x2c = 1); call 0x142b761d0(entity, &initdata) }` then `jmp 0x142f79510(entity, transform, 0, 1)`
  (set the transform and notify). ReSkate comment: runs the entity's `+0x88/+0xc8` lifecycle callbacks.
- Tool: IDA 9.4 MCP. Offset `addr.h` = IDA ea - `0x400000`. Nothing validated on console.

## Result

PS4 has **no single `initialize_placement` function**. The same two steps exist as inlined loops; both are reproducible with plain virtual calls.

| Name (IDA) | IDA ea | `addr.h` offset | Role | Safe prologue | Confidence |
|---|---|---|---|---|---|
| `rs_entity_init_collection` (`sub_6049EE0`) | `0x6049ee0` | `0x5c49ee0` | runs the init pair on every entity of a collection (`a2 == 0` branch builds EntityInitData and calls the pair) | 17 | `probable` |
| `rs_entity_init_creation_list` (`sub_5F83C40`) | `0x5f83c40` | `0x5b83c40` | same pair for the entities of a creation list page (PC `native::initialize_creation_list`) | 17 | `probable` |
| `rs_entity_init_one_profiled` (`sub_609F5E0`) | `0x609f5e0` | `0x5c9f5e0` | same pair for one entity, wrapped in the `"EntityInit"` profile scope; also holds the destroy fallback | 36 | `probable` |
| `rs_skater_entity_init_a` (`sub_1F94AE0`) | `0x1f94ae0` | `0x1b94ae0` | skater entity (`0xbd7be50`) vtable slot `+0x90` | see decompile | `probable` |
| `rs_skater_entity_init_b` (`sub_616AD30`) | `0x616ad30` | `0x5d6ad30` | skater entity vtable slot `+0xd0` | see decompile | `probable` |
| `rs_entity_set_world_transform` | `0x1f94590` for the skater vtable (generic `0x616b460`) | `0x1b94590` | slot `+0x178` (`multiplayer_entity_transform.md`) | 9 | `sûr` semantics |

First 16 bytes: `6049ee0` and `5f83c40`: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` (32: `... 48 48 8b 05 38 bb 1f 06 48 85 f6 48 8b 00 48 89` and
`... 48 48 8b 05 d8 1d 2c 06 48 8b 00 48 89 45 d0 48`); `609f5e0`: `55 48 89 e5 41 57 41 56 41 55 41 54 53 50 48 8b` (32: `... 53 50 48 8b 46 28 4c 8b 62 10 48 89 d3 49 89 f6 41 b5 01 a9`).
These are for the log only: **we call the entity vtable directly, we do not hook these.**

## PS4 sequence for one entity `E` (from the `a2 == 0` branch of `rs_entity_init_collection`, decompile `sub_6049EE0`)

```
struct EntityInitData {          // 0x38 bytes, on the stack
    void* vtable;                // +0x00  = base + 0xbf57830 (IDA 0xbf57830)
    u64   zero[4];               // +0x08..+0x27 = 0   (the a2 != 0 branch stores a context pointer at +0x08)
    u32   v28;                   // +0x28  = 1          (PC: derived from the context; creation-list loop: 0)
    u16   w2c;                   // +0x2c  = 257 (0x0101)  (PC: 1)
    u8    b2e = 0;               // +0x2e
    u8    b30 = 0;               // +0x30
    u32   d34 = 0;               // +0x34
};
if (!(*(u64*)(E+0x28) & 8)) {                         // not yet initialised   (PC: test byte [rcx+0x28],8)
    vt = *(void***)E;
    if (!(*(u64*)(E+0x28) & 0x40)) { vt[0x90/8](E,&id); vt[0xd0/8](E,&id); }   // PS4 +0x90/+0xd0  (PC +0x88/+0xc8)
    else                            {                    vt[0xa8/8](E,&id); }
}
vt[0x178/8](E, matrix64);                              // rs_entity_set_world_transform (PC place_entity)
```

For the skater vtable `0xbd7be50` the slots hold `+0x90 = sub_1F94AE0`, `+0xa8 = nullsub`, `+0xd0 = sub_616AD30`, `+0x178 = sub_1F94590`
(read from the vtable in IDA). `byte [E+0x28] & 8` is the "initialised" bit, the same bit the S0 probe reads in the logged flags
(`entity ... flags +28 2206301e`: bit 3 is set on the live skaters, 0x1e = 0b11110).
Because the descriptor already carries the world matrix (`desc+0x40`), the entity may already be placed when `rs_entity_create` returns;
the extra `+0x178` call is harmless and is what ReSkate's `initialize_placement` does.

## Evidence

- `sub_6049EE0`, `sub_5F83C40` and `sub_609F5E0` all contain the pair `vtable[+144]`, `vtable[+208]` / `vtable[+168]`, guarded by `[E+0x28] & 8`
  and `& 0x40`, and build the same `off_BF57830` object (field values listed above). 60+ other functions build that object (list from the data xrefs).
- PC `0x2f7d670` guards on the same bit (`test byte [rcx+0x28],8`) and builds a stack object that is passed to the first lifecycle call.
- The values of `+0x28` and `+0x2c` differ between the PS4 callers (`1`, `0x0101` in the collection loop; `0` in the creation-list loop) and PC
  (context dword, `1`): `à vérifier` which is required for a skater. Cheapest path: copy the values `rs_entity_init_collection` uses.

Confidence: `probable` for the sequence, `à vérifier` for `v28`/`w2c` on the skater (a probe that hooks the init pair on the game's own skater can log the
InitData it sees).
