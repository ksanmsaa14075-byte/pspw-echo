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

## Validé console (2026-11-26, Skate3Improved, `033493b`, probe enabled)

The probe installed (`installed at 0x780e0b0`) and fired. **One** miss before the crash:

```
resource_lookup_probe: miss #1 'world/props/common/trash/cmn_prp_trashscatter_01/cmn_prp_trashscatter_01_takeoutbox_d_mesh' caller e+0x7575215
crash: signal 11 code 1 addr 0xc0 ... rip e+0x7575261 ... rax 0x0 ...
```

So the crash is **not** a missing shader — it is a missing **mesh** (a common trash-scatter prop, `_d` LOD). The name is
not in the merge drop list (`merge_drops.log` names only dropped resources, mostly `0E2B02F7` shader bytecode; zero
`mesh`), so the mesh **resource** header is present on PS4 (37955/38003). Its **chunk** (geometry) is almost certainly
among the ~21495 dropped chunks (Skate3Improved lists 48038, PS4 has 26543), so the mesh never registers in the
`a1+0x224` table and the lookup returns 0. bedroom works because it never places this prop, so never looks it up.

### Decompile of the crash site (IDA, rs_render_build_effect)

```c
v37 = rs_render_resource_lookup(v36, name, v7);
if ( v37 != nullptr ) { v38 = *v37; _RAX = *v37 & ~6; if (v38 & 4) _RAX = *_RAX; }
LABEL_56: __asm { vmovss xmm0, [rax+0C0h] }   // null path reaches here with rax == 0 (xor eax,eax at loc_7975253)
```

The game's not-found branch (`jz loc_7975253` at `0x7975218`) is broken: it sets `eax = 0` then dereferences it. On
PC the resource always exists, so that branch is dead. On PS4 the dropped-chunk mesh makes it live and it faults.

### Fix chosen: root cause — pull each placed base mesh's own PS4 geometry chunk (merge)

The merge already does this for textures: at index-build it reads each base texture's PS4 chunk GUID from the resource
header (offset 0x28) into `gameindex.tex`, keeps that GUID in `tex_chunks`, and the chunk pass takes it even though no
map lists it. Meshes got none of this, so a placed base MeshSet kept its resource but lost its geometry chunk, the mesh
never registered, and the lookup returned 0.

Generalised the same path to MeshSet resources (`meshSetType 0x49B156D4`) in `src/modmerge/vfs/merge.cpp`:
- `mesh_lod_chunks()`: reads each LOD's geometry chunk GUID (LOD pointer table at 48, pointers count from byte 16,
  geometry chunk GUID at +116 — ReSkate `Engine/Resource/mesh_set`, PC==PS4 layout).
- At `take()`: a `gameindex.mesh` cache (keyed by the resource) like `gameindex.tex`, feeding `mesh_chunks` + a per-resource
  `res_mesh_chunks`.
- Chunk pass now keeps a chunk if `mesh_chunks` names it too; emit pushes a placed mesh's chunks per bundle like
  `ps4_textures` (now `ps4_res_chunks`).
- Decisive log: `base meshes name N geometry chunks, M present on PS4`. M>0 confirms the chunk is recoverable; M==0 for
  this prop would mean the geometry itself is absent and we fall back to a substitute/skip.
- `kStampVersion` bumped (`merge 2026-11-26.14`) to force one re-merge; first merge after the bump decodes every base
  mesh (slow once), later boots read the cache.

Rejected: substitute-at-lookup (renders the wrong mesh, may push the crash downstream) and inline eboot guard (deep,
risky). Both left here only as fallbacks if the base game lacks the chunk.

## Second crash (lu, Skate3Improved, mesh-chunk merge applied, 2026-11-27, fresh3.log)

The merge mesh-chunk recovery worked: the trash-scatter prop miss is gone. One new miss remains before the same crash:

```
population: ... VehiclesAuthority 1 ... MaxVehicles 1000 ...
resource_lookup_probe: miss #1 'world/vehicles/veh_sedan_2020_us_00/veh_sedan_2020_us_00_mesh' caller e+0x7575215
crash: signal 11 code 1 addr 0xc0 ... rip e+0x7575261 ... rax 0x0 ...
```

This is a **traffic vehicle** mesh, spawned at runtime by the living world (`VehiclesAuthority`), **not placed in the
map layout**. The plugin's population suppression (`population=0`, `population_off_base=1`) did not stop it: the authority
layer spawns independently of the manager switches the plugin NOPs.

## Render crash resolved; recovery claim corrected (lu, Skate3Improved, crash5.log, 2026-11-27)

A name-hash miss probe in `merge.cpp` (keyed on the four exact missing resource names) **disproves** the claim above
that "placed-base-mesh chunk recovery only covers meshes the layout references". All four — `veh_sedan` mesh + wheel_f,
`cmn_prp_parkade_bollard_01_a_mesh`, `cmn_prp_rooftopvent_02_..._mesh` — are **carried in g.res**, type `49B156D4`
(MeshSet), `mesh_lod_chunks 3`, and their geometry chunks are **present on PS4** (`base meshes name N geometry chunks,
N present`, no drop). The recovery loop (`merge.cpp`, `for (… : g.res) if resourceType==meshSetType … mesh_chunks.insert`)
has **no layout filter** — it already recovers every MeshSet in g.res. So the misses were never a missing chunk.

crash5.log confirms: **zero** `resource_lookup_probe: miss`, **zero** stand-in fires. The render path is clean; the map
loads to gameplay (client state 13). `render_null_sub` stays on as a safety net.

**Remaining blocker is not render — it is a time-of-day stream hang.** The saved `time_of_day` choice (5) makes
`time_of_day_tick` issue a layer-5 load on Skate3Improved (`time_of_day: load layer 5 … requested 0 loaded 0`); the
game's `PerStateStream` (qword_CE17590) then spins forever in `sub_54D660` (`vtable+0x280 != 0`), called from
`GameSimulationLoop` (sub_84EC6A0), and the hang watchdog trips. See [[hang_watchdog]] / [[world_time_of_day]].

### Fix for this class: stand-in at lookup (`render_null_sub`, on by default)

For runtime-spawned meshes the merge cannot recover from layout, `resource_lookup_probe.c` now returns a zeroed stand-in
resource entry instead of 0 when the lookup misses for `rs_render_build_effect`. Unlike the rejected substitute above
(a real *wrong* mesh, type mismatch, crash pushed downstream), the stand-in is a two-word entry pointing at a zeroed
object: `rs_render_build_effect` reads zero scale (+0xB0/+0xC0) and a zero effect template (+0x40 → `v53 == 0`), so it
takes its **no-effect** path (LABEL_81) and creates no effect instance. The vehicle renders degenerate/absent, no fault.
Low downstream risk because nothing real is substituted. If a later crash shows it only moved the fault, escalate to
keeping all base *vehicle* MeshSet chunks in the merge unconditionally (like base textures), not from layout.
