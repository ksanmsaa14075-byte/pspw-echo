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

Log line: `bundle <name>: its PC shader bytecode is not on PS4, <n> PS4 bytecode added`.

Confidence: **probable**, à tester sur la console.

## To fetch next time the game runs

- `orbiskate.log`: the `PS4 bytecode added` lines, the game index line (it is rebuilt once), and whether the map gets past state 13.
- If the map still crashes at `e+0x768c9ca`: one PS4 emitter graph and the bytecodes after it, e.g. `effects/_global/emittergraphs/eg_meshemitter_01_spawn` (150 bytes at `522150578`, install chunk `2016875820`, archive 23). Check that its `{guid16, u32}` list names `b3d85665-3831-e5f1-571a-47c03b179594`.
