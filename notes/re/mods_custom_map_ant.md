# Custom map: ANT definition partitions (`_af/<guid18>/_def`)

## Crash (bedroom, log `t7`, 2026-11-25, stamp `.6`)

`signal 11 code 1 addr 0x48 rip e+0x743522 rdx 0x0 | calls e+0x75fda0 e+0x6913ad e+0xd8f02e e+0xb27f0b e+0xd88fcd e+0xb14366 e+0xda0a5c …`
216.4 s, client state 13, still on the loading screen (user), right after the game created the skater entity
(`mp probe: the game created a skater entity`, `pose sync: local skater component …, 395 bones`).

| IDA (1.29) | name | first 16 bytes | role | confidence |
|---|---|---|---|---|
| `0xB3C910` | `rs_ant_graph_execute` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 e4` | big ANT graph interpreter (uses `EA::Ant::stl::Allocator`); crash at `0xB43522` | probable |
| `0xF14320` | (not renamed) | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` | "ApplyPoseController" vfunc chain caller | à vérifier |

At `0xB434b8` the interpreter loads `rax = [r9+0xD0]` (`r9 = [rbx]`, the graph's asset), indexes it with a `bextr` of
the current instruction word, masks bit 2 and reads `[ptr+0x48]`. The table entry is NULL: an asset reference the
graph names was never resolved.

## Cause (deduced from the game files, not from IDA)

PS4 1.29 `Gen4b/levels/game/bam_levelroot/bam_levelroot.toc` (local copy `game/uroot/Data`, read with a host tool):
- bundle `gen4b/levels/game/bam_levelroot/bam_levelroot`: 41803 EBX, 20912 resources, 8101 chunks, among them 1966
  `_af/<guid18>/_def`; `bam_coregameassets` has 1 more. 1967 in all.
- the other `_af/` partitions (`toolchanneltodofassetdata`, `*_pos`, `virtcopy*`, `chooser_policy…`) are named the same
  on PC and PS4: the merge found every one by name.
- bedroom's map bundle (its copy of the PC level root) lists 1928 PC `_def`, and none is on PS4 (`not on PS4: EBX
  _af/…/_def`, same 1928 for all 5 maps). A PC `_def` such as `_af/5643f58d-604b-cf7a/_def` is absent from the PS4 TOC.

So the `_def` guid changes with each cook (PC 0.32.2 vs PS4 1.29). The PS4 `_af/` partitions the map takes point to
PS4 `_def` partitions the map's superbundle did not carry: the skater's graph, set up at spawn, read a NULL.

## Fix (merge `2026-11-24.7`, game index format 3)

- The game index records each `_af/…/_def` EBX with its name (tag `ant_def`); format 3 rebuilds it once.
- A map bundle that lists PC `_def` partitions the PS4 game has not gets every PS4 one its superbundle does not list
  yet (all 1967 in the first such bundle, the map's main one).
- Log: `bundle <name>: <n> PS4 ANT definitions added in place of <m> PC ones (the PS4 game has <k>)`.

Confidence: **à vérifier** (no console test yet).

## Leads not acted on

- The map's TOC lacks 28282 of the PS4 level root's 43751 TOC chunks (15469 shared), and its bundles lost 8596 chunks
  (`left out (not on PS4)`): chunk guids changed between the two cooks too. If the next crash is a missing chunk
  (streaming mesh, ANT data), add the PS4 level root's TOC chunks the map lacks the same way.
