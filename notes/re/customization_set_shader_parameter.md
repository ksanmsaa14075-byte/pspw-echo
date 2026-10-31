# set_shader_parameter: typed per-instance shader parameter setter (addEsVector) — confidence `probable`

ReSkate: `addr::native_cosmetics::set_shader_parameter` `0x1312d00`
`(material, const ParamDbKey *key, const NativeValue *value, uint8 priority) -> bool`. The developer board uses it
to insert a colour key the material does not hold yet (`developer_board.cpp`, `write_color`, `binding.node == 0`).

| | |
|---|---|
| IDA name | `rs_set_shader_parameter` (was `sub_123CE30`) |
| IDA ea | `0x123ce30` (end `0x123d83a`) |
| Module offset | `0xe3ce30` |
| First 32 bytes | `554889e54157415641554154534883ec584c8b25e88b000b4189cf4989d04889` |

System V: `rdi` material, `rsi` key, `rdx` value, `ecx` priority (`mov r15d, ecx`).

## Proof

PC `0x141312d00`: `div` of `key->hash` (`[rdx+8]`) by `[material+0x270]`, buckets `[material+0x268]`, compare
`[node+8]`, next `[node+0x40]`; on a hit, compare the priority byte `[node+0x30]`, copy the value to `node+0x10`,
`mov byte [material+0x2f6], 1`; otherwise allocate a node (value type at `value+0x10`, flags `value+0x18`).

PS4 `0x123ce30` (the only one of the 9 functions writing `byte [..+0x2f6], 1` that also reads `+0x268`/`+0x270`):
`mov r13,[rsi+8]; mov ecx,[rdi+270h]; div rcx; mov rdi,[rdi+268h]; ... cmp r13,[r14+8]; ... mov r14,[r14+40h]`;
hit path `cmp [r14+30h], r15b` (priority); miss path reads `[r8+10h]` (value type) and `[r8+18h]` bit 0 — the PC
flow, the PC offsets. Callers `sub_1220A50`, `sub_123DDC0`, `sub_1F603A0` (the last is next to the AppearanceItem Lua
bindings `0x1f5d…`, passes priority 1).

Note: the Lua name strings `addEsVector` / `addMaterial` (`0xa6b45c2` / `0xa6b4530`) have no code or data reference
on PS4 (raw RIP-relative `lea` scan of `.text` and 8-byte pointer scan): the binding is not reachable by its name.

Material layout used by ReSkate and seen here: parameters map `+0x268` (buckets), `+0x270` bucket count, node next
`+0x40`, node key hash `+8`, value `+0x10`, priority `+0x30`, changed byte `+0x2f6`. The parameter count `+0x274`,
node type `+0x20` and flags `+0x28` are not proven on PS4 yet.
