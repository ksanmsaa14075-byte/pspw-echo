# material_item: attach a material instance to its AppearanceItem — confidence `probable`

ReSkate: `addr::native_cosmetics::material_item` `0x1330480` (`(material, item)`; used by layer_materials / the
`addEsShaderPreset` path). Not needed by the offline customization features: listed because it identifies the
material walk of `rs_publish_materials`.

| | |
|---|---|
| IDA name | `rs_material_item` (was `sub_1219F40`) |
| IDA ea | `0x1219f40` (end `0x121bdea`) |
| Module offset | `0xe19f40` |
| First 32 bytes | `554889e54157415641554154534883ec68488b05d8ba020b48897588488b0048` |

## Proof

PC `publish_materials` calls `0x141330480(rcx = material variant, rdx = item)` on every variant of the named material
map. PS4 `rs_publish_materials` calls `sub_1219F40(rdi = [node+8..+0x20], rsi = item)` at the same place
(`0x1219966`, `0x121999c`, `0x12199d2`, `0x1219a08`). Body not compared in detail: `probable`.
