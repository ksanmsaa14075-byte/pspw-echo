# Named render-resource lookup and the Skate3Improved render crash

## Crash (lu, Skate3Improved, hang fix applied, 2026-11-26)

```
rc2_null_guard: NULL resource descriptor #12..#16 ... caller e+0x9cc4a (rs_rc2_frame_prepare)
crash: signal 11 code 1 addr 0xc0 ... rip e+0x7575261 | calls e+0x74c3de5 e+0x7553bd8 e+0x7553707 e+0x7906dd8 ...
```

`e+0x7575261` (IDA `0x7975261`, in `sub_7974E20`) is `vmovss xmm0, dword ptr [rax+0C0h]` with `rax == 0`: a float
read at +0xC0 of a NULL render object. Reached once the emitter-graph hang fix lets the map load past spawn
(see [[hang_watchdog]]).

## IDA (1.29)

| IDA | offset (addr.h) | name | first 16 bytes | role | confidence |
|---|---|---|---|---|---|
| `0x7974E20` | `0x7574e20` | `rs_render_build_effect` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` | the crashing caller; its lookup result is dereferenced with no NULL check (range `0x7574e20..0x757593b`) | sûr |
| `0x780E0B0` | `0x740e0b0` | `rs_render_resource_lookup` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 28` | djb2 of the name string in arg `a2`, searches the table at `a1+0x224`, returns the entry or 0 when absent | sûr |

Lu in `sub_780E0B0` (prologue, confirmed by bytes): `movzx edx, byte ptr [rsi]` (`0f b6 16`) reads the first byte of
the name, `mov r12, rsi` saves the name pointer, `mov r13, rdi` saves `a1`, `test dl,dl; jz` returns 0 on the empty
string. So `a2` (rsi, System V) is a null-terminated name string; the function hashes it and looks it up.

Lu in the crash path of `sub_7974E20` (IDA):
- `0x7975210`: `call sub_780E0B0` → `0x7975215`: `test rax,rax` → `0x7975218`: `jz loc_7975253`.
- `loc_7975253`: `xor eax,eax`, falls through to `0x7975261`: `vmovss xmm0, [rax+0C0h]`. So the not-found path sets
  `rax = 0` and then reads `[0+0xC0]` anyway — the game never guards the resource-not-found case here.

No ReSkate `addr::` entry: ReSkate does not touch this path (PC has the resources).

## Probe (`resource_lookup_probe`, `src/features/render/resource_lookup_probe.c`)

Hooks `render_resource_lookup`, forwards it unchanged (preserving `a3` in xmm0), and when it returns 0 to a caller
inside `rs_render_build_effect` logs the missing name (capped at 32). Read-only: nothing patched. Site
`render_resource_lookup` + macros `ADDR_RESLOOKUP_CALLER_LO/HI` in `src/build/ps4-1.29/addr.h`.

Goal: name the resource Skate3Improved looks up and lacks, to tell a substitutable EBX (like the emitter-graph
hang fix) from raw GPU shader bytecode (`0E2B02F7`, see [[mods_custom_map_render]]) that cannot be cloned.

**Open (needs console test):** boot Skate3Improved, read the `resource_lookup_probe: miss` lines. Then decide:
substitute (merge-side, if EBX) or dead end (if the missing names map to the 15 PC-only shader bytecodes).
