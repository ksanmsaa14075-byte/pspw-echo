# publish_materials: AppearanceItem named material map -> render meshes — confidence `probable`

ReSkate: `addr::native_cosmetics::publish_materials` `0x1331420` (`Engine/Game/Build/20260929/native_cosmetics.h`),
used by `Extension/Customization/developer_board.cpp`, `developer_hoodie.cpp`, `board_material.h`.
Signature `(AppearanceItem *item, int map_index)`; ReSkate always passes `map_index = 0`.

| | |
|---|---|
| IDA name | `rs_publish_materials` (was `sub_1219860`) |
| IDA ea | `0x1219860` (end `0x1219f39`) |
| Module offset (`addr.h`) | `0xe19860` |
| First 16 bytes | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` |
| First 32 bytes | `554889e54157415641554154534883ec38488b05b8c1020b488d9f1802000048` |

The first 16 bytes are the generic Clang prologue: a hook/call check must compare all 32.

## Proof (static, IDA 9.4 `eboot_129.i64` + PC `Skate.exe` objdump)

PC `0x141331420`: `r13 = item + (edx == 1 ? 0x218 : 0x1f0)` (two named material maps), walks every node
(`[r13]` buckets, `[r13+8]` count, node variants at `+8..+0x20`, next `+0x28`), calls `0x141330480(material, item)`
on each variant and ORs the material bytes `+0x2f5` / `+0x2f6`; then the item's mesh list `+0x90/+0x98`.

PS4 `0x1219860` (found by a byte scan: the only function with both `0x218`/`0x1f0` immediates within 40 bytes AND
`+0x2f5`/`+0x2f6` displacements):
- `lea rbx,[rdi+218h]; lea rcx,[rdi+1F0h]; cmp esi,1; cmovnz rbx,rcx` — same map choice;
- variants `[r15+8]`, `[r15+10h]`, `[r15+18h]`, `[r15+20h]`, each `call sub_1219F40(material, item)` then
  `movzx eax, word [rax+2F5h]`; next `[r15+28h]` — same node layout as PC;
- then `[r12+90h]`/`[r12+98h]` mesh list with virtual calls `+0xa8`/`+0xa0` (PC `+0x98`/`+0xa0`: vtable shift),
  item `+0x1e8`, material `+0x2b8` — same fields as PC.

Callers: `sub_121D740(item, a2)` (`publish(item, 0)` when `item+0xb0 & 2`), `sub_121E190(item)` (`publish(item, 1)`),
`sub_128F160` (`publish(x, 0)`). `sub_121D740` is in the item vtable at `0xbd02c18` (AppearanceItem); `item+0xb0 & 2`
is the same "item built" bit ReSkate tests before reading a controller's materials.

Not validated on console. Never called by the plugin yet.
