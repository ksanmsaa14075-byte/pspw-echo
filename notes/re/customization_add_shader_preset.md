# add_shader_preset: Lua item:addEsShaderPreset — confidence `sûr` (identity), body differs from PC

ReSkate: `addr::native_cosmetics::add_shader_preset` `0x52cb70`, hooked by `preset_lookup_guard.cpp` so an item whose
shader preset is not loaded goes without it instead of crashing. Only matters for cosmetic **mods** (phase 3).

| | |
|---|---|
| IDA name | `rs_add_shader_preset` (was `sub_1F5DCC0`) |
| IDA ea | `0x1f5dcc0` (end `0x1f5df0a`) |
| Module offset | `0x1b5dcc0` |
| First 32 bytes | `554889e54157415641554154534883ec38488b05587d2e0a488d1594b75c08be` |

## Proof

The AppearanceItem Lua method table built by `sub_1F7B1D0` registers `sub_1F5DCC0` under the string
`"addEsShaderPreset"` (`0x1f7b438: lea rcx, sub_1F5DCC0; 0x1f7b43f: lea rsi, aAddesshaderpre; call sub_6831820`),
between `addDingoMorphPreset` (`sub_1F5DAC0`) and `disableRenderbonesOnPart` (`sub_1F5DF10`).

Decompiled: argument 1 `AppearanceItem`, 2 `AppearanceMaterial`, 3 `BundleRefLoaderRef` (`sub_6835DA0(L, n, type)`);
the preset is `(*ref)->vtable[+0x20](*ref, 0)` when `*ref` is non-null, else 0, and `preset + 24` goes to
`sub_128D660(&ymmword_C872F88, qword_C915DF8 /* UI allocator */, preset + 24)` unchecked; then bit 2 of byte `+0xb0` of the object `sub_128D660` returns is set.
PC reads the argument through two separate calls (`script_preset_reference`, `referenced_preset`): on PS4 they are
inlined, so ReSkate's guard (which hooks those) cannot be ported as is: a PS4 guard would hook `rs_add_shader_preset`
itself and return 0 when `*ref` or the preset is null. `named_lookup` (PC `0x16fc900`) not searched.
