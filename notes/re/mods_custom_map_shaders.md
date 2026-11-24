# Custom map load: VFX emitter shader bytecode (bedroom, Mirage)

## The crash (console logs, 2026-11-24, merge stamp `2026-11-24.4`)

```
crash: signal 11 code 1 addr 0x20 rip e+0x768c9ca rdi 0x7807 rsi 0x0 rdx 0x9495173b rax 0x0 rbx 0x102c6417b0
| calls e+0x539de39 e+0x53647cb e+0x538853e e+0x53804dc e+0x84bdfcb e+0x620bd0f ...
```

- Bedroom: about 1.3 s after client state 13.
- Mirage: the same rip, registers and call stack, about 2.8 s after client state 13.

Both runs use the same merged patch, and both maps' TOCs copy the same `bam_levelroot` bundles (`vfx_global`, `bam_coregameassets`, ...).

## Functions (IDA 1.29, renamed, no ReSkate `addr::` entry)

| IDA | Name | First 16 bytes | Confidence |
|---|---|---|---|
| `0x7A8C910` | `rs_shader_program_from_bytecode` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` | sûr |
| `0x7A8BFA0` | `rs_shader_bytecode_find` | `55 48 89 e5 41 56 53 48 83 ec 30 4c 8b 35 7e 9a` | sûr |
| `0x7A995A0` | `rs_shader_bytecode_manager_init` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` | sûr |
| `0x579D750` | `rs_emitter_shaders_bind` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` | probable |

None of these is hooked or patched: the fix only changes merged files.

### `rs_shader_program_from_bytecode(rdi, name, data, must, ...)`

1. `r13 = data`, and `[r13+0x30]` is an array of 20-byte `{guid16, u32}` entries. The count is at `[array-4] & 0x7FFFFFFF`.
2. The function keeps the entry whose u32 equals `qword_CD52638->vfunc+0x10()` (the platform or permutation id).
3. `rs_shader_bytecode_find(guid)` then looks up that entry's guid.
4. On NULL with `must` (`ecx`) set, it returns NULL. With `must` = 0 it falls through to `mov rax, [rax+20h]` at `0x7A8C9CA`: this is the crash, `addr 0x20`.

Crash context, raw words:
- `r12 = 0xA659E02`: the name argument. The byte that follows is `EmitterParamGlobal`.
- `r15`: the matched entry, on the heap.
- `r13`: the data.

### `rs_shader_bytecode_find`

It locks `qword_CD51318`, then searches in two steps:
1. The loaded-resource map, through `(*(CD51318+8))->vfunc+0x40`.
2. A sorted 24-byte `{guid, ptr}` vector at `+0x10`/`+0x18`, binary-searched with a `movbe` compare.

`qword_CD51318` is allocated by renderer init `sub_78FE960` at `0x78FE9E1`. `rs_shader_bytecode_manager_init` (called at `0x78FE9FD`) sets `[a1+0x20] = 0x0E2B02F7`, the type of the `shaders/bytecode/<guid>` resources, and registers the manager with `qword_CDA9E50`.

### Caller

`rs_emitter_shaders_bind` (`0x579D750`) takes `a4` = the emitter asset (`sub_5763BD0` passes `*(a3+72) & ~4`). It calls `rs_shader_program_from_bytecode(..., &byte_A659E02, (ref & ~3) + 32, 0, ...)` on the resource refs at asset `+296`, `+416`, and `+352` when byte `+624` is set. This is a VFX emitter's shader programs, with `must` = 0.

## Why the bytecode is missing

Scratchpad dumps of the bedroom TOC (`dingolevel_reskate_bedroom2.toc`, mod cas in `defaultinstallpackage`) and of the PS4 BAM TOC:

- The map's PC bundles list 17 `shaders/bytecode/<guid>` resources of the game:
  - `bam_levelroot/vfx_global`: 2;
  - `bam_coregameassets`: 6;
  - `dingolevel_reskate_bedroom2`: 7;
  - `busstops`: 2.

  The 15 unique guids are not in the PS4 dump at all ("not on PS4" in the log, 93 such lines over all the maps).
- The same bundles list the game's emitter graphs (`0x78791C75`, e.g. `effects/_global/emittergraphs/eg_meshemitter_01_spawn` and `_sim`). The PS4 game has these graphs under the same names, so the merge takes the PS4 copies.
- The PS4 `vfx_global` lists the PS4 graphs together with PS4 bytecode with other guids (`b3d85665-...`, `02105ebf-...`). The PS4 `bam_coregameassets` has 6 bytecodes, none the PC's.

So the merged bundles hold PS4 emitter graphs and no PS4 bytecode. Nothing else loaded holds that bytecode either, so the emitter's `rs_shader_bytecode_find` returns NULL and the game faults.

That the emitter data (`+32` of the ref) is the PS4 emitter graph resource, and its `{guid}` list the PS4 bytecode names, is **déduit**:
- the emitter path, the PS4 bundle contents and the PS4 resource order (graph, then its bytecode) support it;
- no PS4 emitter graph payload was read (`/app0` was not mounted).

## Fix (merge `2026-11-24.5`, game index format 2)

- The game index records the name of every PS4 `0x0E2B02F7` resource. Before, the index held only name hashes.
- A bundle of a new superbundle that lists PC bytecode the PS4 game has not gets every PS4 bytecode the index holds. Only cas references are added, nothing is copied. The BAM TOC has 42 unique bytecodes, 85 KB compressed.
- The PS4 game itself lists the same bytecode in many bundles (306 entries for 42 bytecodes in BAM), so the same bytecode in several bundles is normal.

Console result (log `t5`, stamp `.5`): the `e+0x768c9ca` crash is gone on bedroom (lu dans le log). But the whole game index holds **15662** PS4 bytecodes, not 42. Every bundle that lists PC bytecode got all 15662: vfx_global, bam_coregameassets, the map bundle, busstops, and every `effects_*` of Skate3Improved, for each map. Cost:
- the merge heap took a 64 MiB overflow arena (`heap full`);
- each map's TOCs grew by about 4 MiB;
- the game loads every bytecode of the game with the map.

## Narrowed (merge `2026-11-24.6`)

A bundle now gets only the bytecode its PS4 emitter graphs (`0x78791C75`, taken from the PS4 game) name:
- the merge decodes each graph's payload (150-200 bytes);
- it scans every 16-byte window for the guid of a PS4 bytecode name (`shaders/bytecode/<guid>`), in both byte orders.

This does not depend on the `{guid16, u32}` layout, which is still **déduit**. The PS4 dump shows each graph next to 1 or 2 bytecodes in its own bundle, but not always right after it.

Log line: `bundle <name>: <n> PS4 emitter graphs, <k> PS4 bytecode added, <b> graphs naming none`.
- `b` = number of graphs > 0 and the `e+0x768c9ca` crash back: the guids are not stored as-is in the payload.
- `b` > 0 alone can be normal: a graph may have no bytecode.

## Next crash: `e+0x9d224` (bedroom, log `t5`, 2.5 s after client state 13)

```
crash: signal 11 code 1 addr 0x0 rip e+0x9d224 rsi 0x0 rbx 0x3b | calls e+0x9cc4a e+0x9d5bb e+0x74641b4 ...
```

| IDA | Name | First 16 bytes | Confidence |
|---|---|---|---|
| `0x49CFF0` | `rs_rc2_copy_blocks` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` | probable |
| `0x49C760` | `rs_rc2_frame_prepare` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 e4` | probable |

- `rs_rc2_frame_prepare` walks the list at `[ctx+0xF8]` and calls `rs_rc2_copy_blocks` for each node (`0x49CC45`).
- `rs_rc2_copy_blocks` walks the chunks `{ptrs, count, next}` at `obj+0x210`. It copies 32 bytes from each pointer into a linear GPU buffer (`vmovntdqa [rsi]`, `0x49D224`).
- One pointer of a 0x3b-entry chunk is NULL. This is the per-frame render upload (`sub_78631F0`: graphicsRecorder, presentBackbuffer). It names no resource.

Which object pushed the NULL block is not found: the writer of these chunks was not identified.

Lead in the same log (lu dans le log):
```
brassy-bedroom: chunk dcf7fcad-42ed-4fc8-9d58-e47e8d072001: std::bad_alloc, left out
brassy-bedroom: chunk 302f41b6-87c6-4635-b12b-29e26c5e4b2a: std::bad_alloc, left out
brassy-bedroom: chunk 108db3bb-2527-41ed-adbb-a0d2ff7be5ff: std::bad_alloc, left out
```
- These 3 chunks are the map's own streaming textures (bedroom dump: bundle tails `logical 11010048+174776`, `0+3527188`, `2752512+43704`, with TOC chunks of 1.6 MB, 1.0 MB and 0.55 MB).
- The merge takes them whole (`whole`, first mip 0).
- Logs `t2` and `t3` already left out 1 or 2 of them (CS2_Nuke also left one out). The 15662 bytecodes made it worse.

Cause (déduit, from the code): `in_order` sizes its window from `chunk_cost(bundle file)`, which is twice the stored tail (80 KB for `dcf7fcad`). A whole texture, however, is decoded from its TOC chunk: about 11 MB for `dcf7fcad`. One window (16 MiB of cost, 64 items) therefore held dozens of whole textures, decoded and encoded, all at once. The heap ran out.

Fix: a whole texture counts `logicalOffset + logicalSize`, its decoded size (`bundle_chunk_cost`), so a big texture now has its window to itself. This applies to the bundles of a new superbundle and to the mod chunks merged into the game bundles.

That the missing textures cause the `e+0x9d224` NULL is **déduit**, not shown.

## To fetch next run (stamp `.6`)

- Any `std::bad_alloc, left out` line: there should be none.
- The `PS4 emitter graphs, ... PS4 bytecode added` lines: `k` small (tens), not 15662.
- `heap full` and the peaks of the `heap after` lines.
- The crash line, if bedroom still crashes at `e+0x9d224` with no chunk left out: then the NULL is something else, and the writer of `obj+0x210` must be found (only `0x46F890`, `0x4757D0` and `0x4BE150` write `+0x170`/`+0x210` in `0x440000`-`0x520000`).

Log line: `bundle <name>: its PC shader bytecode is not on PS4, <n> PS4 bytecode added`.

Confidence: **probable**. The `.5` fix was tested on the console: the crash is gone.

## To fetch next time the game runs

- `orbiskate.log`: the `PS4 bytecode added` lines, the game index line (it is rebuilt once), and whether the map gets past state 13.
- If the map still crashes at `e+0x768c9ca`: one PS4 emitter graph and the bytecodes after it, e.g. `effects/_global/emittergraphs/eg_meshemitter_01_spawn` (150 bytes at `522150578`, install chunk `2016875820`, archive 23). Check that its `{guid16, u32}` list names `b3d85665-3831-e5f1-571a-47c03b179594`.
