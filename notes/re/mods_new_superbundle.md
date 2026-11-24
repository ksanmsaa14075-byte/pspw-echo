# mods: a new superbundle (a map's level) in the patch

How the PS4 game (1.29) finds and opens a superbundle that only the patch has, and what the merge
(`src/modmerge/vfs/merge.cpp`, "A mod's own superbundle") writes for it. Addresses are IDA addresses of
`tools/ida/eboot_129.i64` (module offset = IDA − `0x400000`). None is hooked or patched: the merge only writes files,
so nothing goes into `src/build/`.

## Functions

| IDA | role | first 16 bytes | confidence |
|---|---|---|---|
| `0x7CC8D80` | layout manager vtable `0xC0CB1F8` slot `+0x110`: takes `superBundles`, `installManifest`, `head` from the first layer that has a layout.toc (the Patch layer when the patch holds one) | `554889e54157415641554154534881ec` | probable |
| `0x7CB8A60` | slot `+0x1C0`: mounts a superbundle by name, layer after layer (`/LCU`, Patch, Data) | `554889e54157415641554154534881ec` | probable |
| `0x7C8AEA0` | path builder: layer prefix + name + the path object's extension (mode 2 drops the name's first component) | `554889e541574156415541545350837f` | probable |
| `0x7C8B110` | `.toc` extension of path vtable `0xC0CAF10` (`lea rax, 0xA77C243` → `".toc"`) | `488d052c11af02c39090909090909090` | sûr |
| `0x7C8B120` | `.sb` extension of path vtable `0xC0CAF48` (`lea rax, 0xA77C248` → `".sb"`) | `488d052111af02c39090909090909090` | sûr |
| `0x7D093E0` | TOC header byte swap, called by `0x7CB8A60` at `0x7CB9033` on each TOC it reads | `448b078b5704440f38f1070f38f15704` | sûr |

## Proof

- `0x7CB8A60` builds the TOC path with the `.toc` path object (`0xC0CAF10`), reads it through `0x7C8A600`
  (`sub_8DC47A0(..., 0x2000001, path)`), and after `0x7D093E0` reads the TOC flags at header `+0x2C`
  (`mov ebx, [rax+2Ch]` at `0x7CB9040`): `v53 = ((flags & 3) == 0) + 1`. With `flags & 3` set (a patch TOC, 1 or 3)
  it goes on to the next layer and loads it below; with `flags & 3 == 0` (the PS4 game's TOCs, flags 4, and a whole
  TOC, flags 0) it stops there. A layer without the file gives `v53 = 0` and the next layer is tried.
- `0x7D093E0` swaps the 12 header words, and the 3 Huffman words (`+0x30..+0x38`) only when `flags & 4`: a TOC
  with plain names (no bit 4) has the same 48-byte header as `write_patch_toc` writes.
- `0x7CC8D80` reads `superBundles` from the first layer with a layout only (earlier session, decompiled): the
  patch's `layout.toc` must list every superbundle the game is to know, its own included.

So a new superbundle needs, in the patch folder (`/mods/patch/` → `/data/OrbiSkate/mods`, validé console):
- a row `{name: "Gen4b/<path>"}` in `superBundles`, in name order (ReSkate `mod_merge_layout.cpp`: the engine
  searches the list in order), and the name in its install chunk's `superbundles` (ReSkate: without it the level is
  requested and waits for content that is never located);
- `Gen4b/<path>.toc`, flags 0 (no lower layer has it).

That the level asset `levels/game/<x>/<x>` maps to the superbundle `Gen4b/levels/game/<x>/<x>` is déduit from the
PS4 layout (every PS4 level is named that way), not proven in IDA.

## What the merge writes (merge.cpp)

- Every bundle of the mod's TOC, named `gen4b/...` as the PS4 TOCs name theirs.
- The mod's own files: EBX (repaired), textures (`tex::ps4_header`, `tex::to_ps4`), MeshSet, Lua, chunks, TOC chunks,
  as for the existing superbundles. Other resource types are left out (counted in the log).
- The game's files the PC bundles list (patch bit 0, in the PC cas): looked for in every superbundle of the PS4
  layout, EBX and resources by lower-case name, chunks by guid, and taken as the PS4 game has them (PS4 sha1, size,
  meta, cas location, chunkMetadata entry). A PS4 texture brings its own PS4 chunk (guid at header `+0x28`), from its
  bundle or its TOC. What the PS4 game has not is left out and counted.
- The file guids of the mod's EBX join the EBX the PS4 game will have, so the edits of `dingolevel_root` and the
  level's description that import them are no longer turned down.
- `layout.toc`: the superbundle in `superBundles` and in the install chunk the mod's layout puts it in
  (`configurations/layout/defaultinstallpackage` if none).
- Live merge: a new superbundle the mounted layout does not list throws `NeedsRestart`.

## What blocks a map from loading whole (open, to test on the console)

1. **Physics `0x41759364`**: the mod's collision (Mirage: 107 of its own). Taken as-is since merge `2026-11-24.3`: the
   PS4 eboot reads the PC layout (`mods_custom_map_load.md`, probable). A left-out resource that an EBX names is a
   crash, not a missing feature: the reference keeps its raw resource id (Mirage's loading screen image set, same note).
2. **Shader block depot `0x73312045`** and **Enlighten `0x70C5CB3E`** (Mirage: 1 of each of its own): taken as-is since
   `2026-11-24.3`, PS4 form not compared (à vérifier).
3. **Shader lookups** `programLookup 0xE2E6955B` / `textureLookup 0x2D254A89` of `dingolevel_root`: not rebuilt.
   The game's PC shader bytecode (`0x0E2B02F7`) is not on PS4: since merge `2026-11-24.5` a bundle that lists it
   gets the PS4 game's bytecode instead (VFX emitter crash, `mods_custom_map_shaders.md`).
4. **The game's PC-only files**: names with `win32`, and the PC texture chunks (Mirage: 28285 of its 43754 base TOC
   chunks have no PS4 guid; the PS4 textures bring their own). An EBX that imports a file left out reads it as null.
5. **Flags 0 and plain names on PS4**: the reader takes them (proof above), not yet seen on the console. The bundle
   and chunk perfect hashes are ReSkate's (`write_patch_toc`), accepted by the PC game.
6. **Time and heap**: one read of every PS4 manifest (6003, 125 MiB on 1.29) per new superbundle, and the mod's main
   bundle holds 42854 EBX and 21849 resources (Mirage). Not measured on the console.

Host check (2026-11-22): `make modmerge-merge-test DATA=<local copy of layout.toc and the Gen4b TOCs>` on Mirage alone,
without the PS4 cas (the game was not running, `/app0` not mounted), so the PS4 manifests in cas were not read: only
the 15469 base TOC chunks were found, no EBX, resource or bundle chunk of the game's (59506 EBX, 30186 resources, 8723
chunks and 28285 TOC chunks left out in that run). Result: 44 bundles, the mod's 1057 EBX, 703 resources (698
textures converted), 703 chunks and 705 TOC chunks read back with matching sha1 and sizes; flags 0 in the TOC header;
`superBundles` gets the row between `dingolevel_mpr` and `dingolevel_root`, `defaultinstallpackage` the entry; the
map stays in `levels.txt`. Left out: 107 physics, 1 shader block depot, 1 `0x70C5CB3E`, 360 TOC chunks of texture
format 63 (no PS4 conversion). The `dingolevel_root` and description edits were not merged in that run (their PS4
bundles are in cas). The base lookups and the whole patch are to be checked on the console.
