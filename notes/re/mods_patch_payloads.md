# mods — what a Patch-layer payload must look like (texture override, phase 0)

Validated on console 2026-11-21: `pc/pkg/texture_override.py` filled `gen_shirt_tshirtrelaxed_c` (BC7, chunk
`f627b3cd25abd06faf73ee698defaaa5`) with magenta. Every "… Tee" turns magenta and Summer Camp (`DingoLevel_MPR`)
loads. Each failed run below is one rule.

## Archive index: never one Data uses

- The CAS resolver probes each package archive layer by layer and keeps the first file it finds (vfs_file_exists
  from `0x7c8a975`, notes/re/mods_vfs_exists.md): `/mods/patch/Gen4b/configurations/layout/<package>/cas_NN.cas`, then
  `/native_data/Data/...`. A patch `cas_01.cas` therefore hides Data's `cas_01.cas` for **every** location
  `(any patch, chunk, 1)` (log `o12`: the patch file found, no Data probe after it). Result: noise on the shirt and
  Summer Camp loading forever.
- Rule (ReSkate `mod_merge.cpp` `claim()`/`declare()`): take the lowest index that has no file in the package folder
  and that `layeredInstallChunkFiles`/`unlayeredInstallChunkFiles` do not declare for that folder (Data ships an
  undeclared `initialinstallpackage/cas_02.cas`). Declare it in the patch `layout.toc`: an 8-byte record
  `[archive u16 LE][install chunk u32 LE][0 u16]` inside its install chunk group, in archive order, then fix the
  LEB128 sizes of the field and the root object. The layout reader keeps one list per layer
  (`sub_7CBC230`, string `layeredInstallChunkFiles` at `0xa77c5b2`, xref `0x7cbc254`).

## Texture header: the mip offsets are encoded positions

- In the 180-byte header, the first two u32s (skipped by ReSkate `read_texture_header`) are the byte positions, in the
  **encoded** chunk, of the blocks that start mips 1 and 2. Original: `(430864, 558379)`, i.e. Kraken blocks that
  decode from `0x100000` and `0x140000`. The streamer seeks there. Left unchanged over raw 64 KiB blocks
  (`0x10008` bytes each), they point mid-block: still noise, and Summer Camp still loads forever.
- Rule: map each offset to its decoded position on the original stream (it must be on a 64 KiB block), then to
  `decoded / 0x10000 * 0x10008` in the raw stream. Here `(1048704, 1310880)`.
- The header is a bundle resource: every bundle that holds it gets the new header from the patch archive
  (102 bundle-ref-table bundles, e.g. the thrasher `tshirtrelaxed` colourways).

## Bundle manifest: unframed, sha1 of the stored bytes

- The game stores every bundle manifest (region entry 0) as is, **without** CAS block framing (all bundles of
  `items.toc`; the `0xd6` read as a "compression" byte is the manifest magic). A manifest wrapped in raw blocks left the bundle
  unloaded, and the game crashed on the NULL manifest at `0x7cb047a` (`sub_7CB0440`, `mov rax, [rsi]`, `rsi` 0;
  callers `sub_7CE2040`/`sub_7CE2110` via `sub_7CE26C0`, manifest at `*(state+2208 + 32*idx + 16)`).
- Region entry `j ≥ 1` has the sha1 of its **stored** (encoded) bytes at manifest offset `16 + 20*j`. It is rewritten
  for every entry moved to the patch archive. Nothing records the manifest's own sha1.

## Other

- Raw CAS blocks: `>Q (len << 32) | (0x00 << 24) | (0x7 << 20) | len`, 64 KiB, the same as ReSkate's `encode_cas`.
  Patch CAS files are padded to 4 KiB like the game's (not proven needed).
- Confidence: **validé console** (2026-11-21) for the rules above. The IDA addresses are only crash and log evidence;
  nothing is hooked or patched there.
