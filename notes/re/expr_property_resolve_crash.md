# Expression VM property-path resolve: crash on a corrupt registry node (Bo2_Grind)

Game version 1.29. Reached through our expression hook, but the fault is in the game's own code: our
`execute_profiled_expression_hook` (`src/runtime/expressions.c`) only forwards to the original via its stub.

## Crash (lu, `bo2b` Bo2_Grind, 2026-11-26, after the crash.c truncation fix)

```
crash: signal 10 code 3 addr 0x7821030 thread 0x880f51640 rip e+0x7421030
rdi 0x103fbf67b8 rsi 0x103fbf6820 rdx 0xfb1273d2 rax 0x0 rbx 0x7ee62d160 rsp 0x7ee62d0c0
| calls e+0x1753eea e+0x599d778 e+0x1341576 p+15304 e+0x5927377 e+0x5926e5f e+0x812860f e+0x815946d e+0x817a805 e+0x4d1dc9f
```

signal 10 = SIGBUS, code 3 (`BUS_OBJERR`). rip `e+0x7421030` = IDA `0x7821030`. `transform_run` did **not** fire,
so this is **not** the render-object crash (`e+0x80ec9c3`, `render_object_watch.md`): a different Bo2 crash, revealed
once the decoded line survived.

## Call chain (IDA, innermost first; IDA = offset + 0x400000)

| frame | IDA | name | role |
|---|---|---|---|
| rip (fault) | `0x7820F70` | `sub_7820F70` | `mov r10, [r10+8]` at `0x7821030`: binary search of an object's property table |
| `e+0x1753eea` | `0x1B53AA0` | `sub_1B53AA0` | dotted-path resolver: splits a name on `.`, djb2 hash (5381), per-segment lookup; calls `sub_7820F70(node, &key)` |
| `e+0x599d778` | `0x5D9D6A0` | `sub_5D9D6A0` | resolves a named variable in the global registry `qword_C91B780` under a mutex; boolean result (`rs_bool_type`) |
| `e+0x1341576` | `0x1741070` | `execute_profiled_expression` | the hooked game function (`addr.h` offset `0x1341070`), run via our stub |
| `p+15304` | plugin | `execute_profiled_expression_hook+264` | our hook; the `+264` return is after the stub call (`expressions.c:70`) |
| `e+0x5927377` | `0x5D27377` | `rs_menu_expression_publish` | game caller of the expression |

## What faults

`sub_7820F70`, decompiled: binary search of a sorted array of entries. The faulting line is
`v13 = **(_DWORD **)(*(_QWORD *)v12 + 8LL)` — load `p = *(QWORD)v12`, then read `[p+8]` (the `mov r10,[r10+8]`).
`p` is a non-canonical / unmapped pointer. `v12` is inside the property array of the node handed in by `sub_1B53AA0`.

So: a Bo2 expression executes, resolves a named variable path in the global registry, and one registry node's
property table holds a dangling pointer. SIGBUS `BUS_OBJERR` fits a page that can no longer be faulted in (freed /
reused block), consistent with the other custom-map crashes.

## Déduit, à vérifier

- Not the plugin. Our hook forwards unchanged; the pre-helpers returned before the stub call (frame order proves the
  fault is inside the original). Without the hook the game runs the same original and hits the same node.
- Same family as `mods_custom_map_render.md`: Bo2's merged EBX registers a property / object whose type or asset is
  absent on PS4, leaving a dangling registry entry. The lever is the merge (make the referenced resource present), not
  the plugin.
- `rdx 0xfb1273d2` is a hash-shaped value (the segment hash being looked up). `rdi`/`rsi` are the VM
  (`0x103fbf67b8`, `0x103fbf6820`), not the faulting pointer.

## Merge-drop diff: not a dropped named asset (lu, forced re-merge, 2026-11-26)

Forced a full re-merge and diffed Bo2_Grind's `not on PS4` named drops against **bedroom** (a custom map that does not
crash): the two lists are **identical** — Bo2_Grind drops no EBX or resource that bedroom keeps. So the dangling
registry node is **not** a named asset the merge left out. It comes from content the merge carries (a property value or
a chunk guid; chunks drop in bulk, ~26000 per map, and carry no name). The merge-drop method that gave Skate3 its hang
lead finds nothing for Bo2. Confirms the fiche: the lever is content-level, needing host EBX analysis or r10 at the
fault, not a drop list.

## Gap

The faulting pointer is in `r10`, which the crash handler does not dump (it dumps rdi/rsi/rdx/rax/rbx/rsp). To name
the corrupt registry node we need either r10 in the dump **or** host-side analysis of which Bo2 EBX property points
at a type/asset missing on PS4. Host EBX analysis is the better lead (it names the resource); adding r10 only gives
the address.
