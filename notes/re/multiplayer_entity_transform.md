# multiplayer: entity world transform setter (`place_entity`) and entity layout — 1.29

- Reference: `addr::skater_entities::place_entity` PC `0x53ed70` ("skater/board entity vtable slot +0x158 transform setter"):
  `mov r9b,1; movzx r8d,r9b; jmp 0x142f7ebc0`. The implementation `0x142f7ebc0` (PC):
  `r11 = [rcx+0x70]; ymm0 = [rdx]; ymm1 = [rdx+0x20]; edx = byte [r11+0xa]; eax = byte [r11+9]; r10 = (rax + 2*rdx) << 5;
  [r11+r10+0x10] = ymm0; [r11+r10+0x30] = ymm1; if (byte [rcx+0x28] & 8) call [vtable+0x108](rcx, &{0,0,r8b,r9b})`.
- Tool: IDA 9.4 MCP. Offset `addr.h` = IDA ea - `0x400000`.

## Result — confidence `sûr` (semantics), `à vérifier` (which vtable is the skater entity)

| Name | IDA ea | `addr.h` offset | First 16 bytes |
|---|---|---|---|
| `rs_entity_set_world_transform` (`sub_616B460`) | `0x616b460` | `0x5d6b460` | `55 48 89 e5 53 48 83 ec 18 48 8b 1d c0 a5 0d 06` |
| copy `0x1f94590` | `0x1f94590` | `0x1b94590` | `55 48 89 e5 53 48 83 ec 18 48 8b 1d 90 14 2b 0a` |
| copy `0xba5a00` | `0xba5a00` | `0x7a5a00` | `55 48 89 e5 53 48 83 ec 18 48 8b 1d 20 00 6a 0b` |

`(rdi = entity, rsi = 64-byte matrix)`. 32 bytes of the generic one: `55 48 89 e5 53 48 83 ec 18 48 8b 1d c0 a5 0d 06 48 8b 03 48 89 45 f0 48 8b 47 70 c5 fc 10 06 c5`
(stack-protector load at byte 9, so a Detour must displace only `push rbp; mov rbp,rsp; push rbx; sub rsp,0x18` = 9 bytes).

## Evidence

- Disassembly: `rax = [rdi+0x70]; ymm0 = [rsi]; ymm1 = [rsi+0x20]; ecx = byte [rax+9] <<5; rcx += rax; eax = byte [rax+0xa] <<6;
  [rax+rcx+0x30] = ymm1; [rax+rcx+0x10] = ymm0; if (byte [rdi+0x28] & 8) { build {0,0x100,1}; call [vtable+0x120](rdi, &x) }`.
  Same algorithm as PC with the notify slot `+0x108 -> +0x120`.
- This exact code is the entry at slot offset **`+0x178`** of 44 distinct vtables (the 45th, `0xbd7be50`, has the copy `0x1f94590`;
  `0xbc55590` has `0xba5a00`). For every one of them the vtable start (two zero words before it) is exactly at `slot - 0x178`, so `+0x178` is
  the PS4 equivalent of PC `+0x158` (4 slots later; the reason, other than the second destructor slot, was not analysed).
  Call it through the vtable of the entity, not by address: `(*(void(***)(void*,const float*))entity)[0x178/8](entity, matrix)`.
- Callers of this routine are all indirect (vtable only).

## Entity layout confirmed by this code and its neighbours

| Field | PC | PS4 1.29 | Evidence |
|---|---|---|---|
| collection pointer | `+0x70` | `+0x70` | set-transform; `sub_B9BAD0` (`[[this+0x18]]+0x70`); `[collection]` back to the entity |
| collection: component count (byte) | `+8` | `+8` | `sub_B9BAD0` (`movzx esi, byte [rax+8]`) |
| collection: first / extra counts | `+9` / `+0xa` | `+9` / `+0xa` | set-transform |
| collection: entries | `+0x10 + i*0x20` (component pointer at `+0x10` of the entry, so `+0x20 + i*0x20` from the start) | same | `sub_B9BAD0` loop `rax+0x10 .. +0x20`, `[entry+0x10]` |
| world matrix | `collection + 0x10 + (first + 2*extra)*0x20` (64 B) | same | set-transform (read the same address to get the root, ReSkate `root_matrix`) |
| state flags (u32 / byte) | `+0x28` (bit 3 = placed/initialized) | `+0x28` | `test byte [rdi+0x28], 8` |
| destroyed flag | `+0x28` bit 10 | byte `+0x29` bit 2 | many tiny destroy helpers: `test byte [rbx+0x29],4` |
| parent/owner | `+0x40` (ReSkate passes it to `destroy_entity`) | `+0x40` | `0x62bf670`: `rax=[rbx+0x40]; rdi=[rax+8]; rsi=rbx; call [[rdi]+0x20]` |
| context | `+0x20` | `+0x20` | `sub_5A7F750` factories use `[a2+0x20..]`; `à vérifier` on the live skater |

Destroy (no standalone `destroy_entity` found, inlined everywhere): `if (!(byte [entity+0x29] & 4)) { bus = [[entity+0x40] + 8]; bus->vtable[0x20/8](bus, entity); }`
(PC `entity+0x28 bit 10`; `bus->vtable[+0x18]`). The bus vtable slot is the one to hook if destruction must be tracked (PC hooks `destroy_entity`).
Its address is not known statically: read it at runtime (`[[bus]+0x20]`) in a probe.

Confidence: `sûr` (algorithm and slot), `probable` (flags/parent), `à vérifier` (which entity class is the skater).
