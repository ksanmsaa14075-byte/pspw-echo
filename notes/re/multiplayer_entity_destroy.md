# multiplayer: entity destruction (`destroy_entity`) and bus reference release — 1.29

- Reference: `addr::skater_entities::destroy_entity` PC `0x2b689f0` (`destroy_entity(entity, owner)`, prefix
  `8b 41 28 4c 8b c2 48 8b d1 48 0f ba e0 0a`): PC body read with objdump: `if (!(dword [entity+0x28] bit 10)) { mgr = [owner+8]; mgr->vtable[0x18](mgr, entity, owner); }`.
  `release_reference` PC `0x2b808d0` (`lock xadd [rcx+0x40]` pattern, frees at 0).
- Tool: IDA 9.4 MCP. Offset `addr.h` = IDA ea - `0x400000`. Nothing validated on console.

## Result

| Name (IDA) | IDA ea | `addr.h` offset | PC | Safe prologue | Confidence |
|---|---|---|---|---|---|
| `rs_bus_release` (`sub_588E450`) | `0x588e450` | `0x548e450` | `release_reference` `0x2b808d0` | 22 | `sûr` |
| `rs_entity_get_bus` (`sub_59B3CB0`, skater vtable `+0x58`) | `0x59b3cb0` | `0x55b3cb0` | owner getter | n/a (7-byte leaf, never hook) | `sûr` (`return [this+0x40]`) |
| destroy (inlined everywhere, manager vtable slot `+0x20`) | address read at runtime | — | `destroy_entity` | — | `probable` for the formula, address **not found** |

`rs_bus_release`: 16 bytes `55 48 89 e5 41 57 41 56 53 50 bb ff ff ff ff f0`; 32: `55 48 89 e5 41 57 41 56 53 50 bb ff ff ff ff f0 0f c1 5f 40 ff cb 0f 85 cd 00 00 00 48 8b 47 30`.
22 bytes RIP-free (the whole `xadd` sequence). SysV: `rdi` = bus. It is `lock xadd [rdi+0x40]` (refcount at **bus+0x40**, the same offset as PC
`acquire_bus` `lock xadd [rcx+0x40]`); at 0 it unlinks the bus, runs its destructor and frees it. The earlier note
(`multiplayer_entity_spawn.md`) searched `[reg+0x90]`, the wrong offset.

## Destroy formula (what to call)

```
E     = entity
owner = ((void*(*)(void*))(*(void***)E)[0x58/8])(E)        // = [E+0x40], the entity's bus
mgr   = *(void**)((u8*)owner + 8)
if (!(*(u8*)(E+0x29) & 4))                                   // destroyed bit (PC: dword [+0x28] bit 10)
    ((void(*)(void*,void*))(*(void***)mgr)[0x20/8])(mgr, E);  // PC passes (mgr, entity, owner); the PS4 sites (e.g. sub_62BF670) pass (mgr, entity) only
```

Evidence: `sub_62BF670` (`test byte [rbx+29h],4; mov rax,[rbx+40h]; mov rdi,[rax+8]; mov rsi,rbx; call [[rdi]+20h]`), `sub_609F5E0` tail, and the PC wrapper.
Passing `rdx = owner` as well is harmless on SysV and matches PC; I recommend `(mgr, E, owner)`.
**The class of `mgr` and the address of its slot `+0x20` are not resolved statically** (the bus ctor `sub_5897690` receives the manager as an argument).
Next probe: log `vtable([[E+0x40]+8])` and `[vtable+0x20]` for a live skater; calling through the vtable needs no address anyway.

After destroying the entity, drop the reference taken in the spawn: `rs_bus_release(result[1])` is done immediately after the create (ReSkate does the same), so
nothing else is held. The entity's own bus (`E+0x40`) is freed by the destroy path.
