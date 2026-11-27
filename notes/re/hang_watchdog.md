# Hang watchdog: the game's hang report and its thread table

## Crash (lu, `t24`, Skate3Improved, stamp `.12`, 2026-11-26)

`signal 11 code 1 addr 0x0 rip e+0x1f15318`. The context's rbp is `0x7eec6be30` and rsp is `0x7eec6bcb0`. The
difference, 0x180, is the frame of `sub_2313C00` (5 pushes and `sub rsp, 158h`). The PS4 shows CE-34878-0.

## IDA (1.29)

| IDA | name | first 16 bytes | role | confidence |
|---|---|---|---|---|
| `0x2313C00` | `rs_hang_report` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` | hang report callback, stored as a function object by `sub_2315440` (`lea rdx, sub_2313C00` at `0x2315547`) | sûr |
| `0x2315318` | (inside `sub_2313C00`) | `c7 04 25 00 00 00 00 11 74 d5 ba` (11 bytes) | `mov dword ptr ds:0, 0BAD57411h`: the deliberate fault at the end of the report | sûr |
| `0xCAFC820` | `rs_thread_table` | (data) | game thread table: 128 entries of 0xc0 bytes | sûr |

Lu in `sub_2313C00`:
- arguments: rdi (kept in r12) is the value set for `"Hang.HeartId"` (`0x2313CC0`: `mov rdx, r12`, then
  `sub_1B2DC90(ctx, "Hang.HeartId", rdx)`). r12 is reused from `0x2313CD2`.
- esi (r15d) is formatted by `sub_16EFCE0` before `"Hang.Instance"`. r15 is reused after that.
- rcx is saved at `[rbp-0x108]` (`0x2313C1B`) and only read afterwards (`0x2313C53`, `0x2313EAE`, `0x231450C`,
  `0x2314D87`). At `0x2313EAE` it is formatted by `sub_16EFEC0` for the value set at `0x2313F5A`,
  `"Hang.SuspectThreadId"`.
- The entry search at `0x2313C4C`: the first qword of each entry of `qword_CAFC820` is compared with `[rbp-0x108]`.
  On a match, `[entry+8]` goes to r14. `"Hang.SuspectSystemThreadId"` follows at `0x231403D`.

Lu in the table's writers:
- `sub_16F3310` at `0x16F3550`: entry `+0` = the thread object's `+0x18`, name copied with
  `strncpy(entry+0x54, thread+0x21, 0x20)`, `entry+0x73 = 0`, then `scePthreadRename(entry+8, …)`. So `+8` is the
  pthread and `+0x54` the name (32 bytes).
- `sub_60CC10` at `0x60CD6C`: entries are searched by `+8` against `scePthreadSelf()`.

No ReSkate `addr::` entry: ReSkate does not touch the watchdog.

Offsets (`addr.h`, IDA − `0x400000`): `ADDR_HANG_WATCHDOG_TRAP` = `0x1F15318`, `ADDR_THREAD_NAME_TABLE` = `0xC6FC820`.

## Diagnostic (`hang_suspect`, `src/core/crash.c`)

When the fault's rip is the trap and its 11 bytes match, the crash handler reads `[rbp-0x108]` (the suspect thread
id). It then logs the name of the matching table entry and its pthread. It only reads: nothing is hooked or patched.

Déduit, **à vérifier**: the suspect thread is the one whose heart stopped beating. The heart name (rdi) and the duration
(esi) are no longer in registers at the trap.

## Validé console (2026-11-26, Skate3Improved, `t_s3b`)

The report fired as designed:
```
crash: signal 11 code 1 addr 0x0 ... rip e+0x1f15318 ... thread 0x880f4f6c0
crash: hang watchdog, suspect thread 0x36325 'GameSimulationLoop' (pthread 0x880f559c0)
```
So Skate3Improved's CE-34878-0 is **not** the render crash (the stream guard fixed that, 79873 pads, no fault).
The **`GameSimulationLoop` thread hangs** and the game's own watchdog traps at `e+0x1f15318` to force the dump.
Throughout the session `pose sync: capture local 0`: the skater never spawns, so the sim loop blocks during the
map's load, probably waiting on an asset that never arrives (Skate3Improved loses extra PC-only shader bytecodes and
the EBX `eg_gesture_spookydance_smoke_flipbook` + two `78791C75`, see `mods_custom_map_render.md` (d)). Open:
capture the suspect thread's RIP to confirm where it waits (needs another thread's context — hard on Orbis).

## Merge-drop diff (lu, forced re-merge, 2026-11-26)

Forced a full re-merge (deleted `patch.stamp`) and diffed each map's `not on PS4` named drops against **bedroom**
(a custom map with no hang). The unique losses:

- **bedroom** (works), **Bo2_Grind**, **Mirage**: drop lists identical — nothing a broken map drops that bedroom does not.
- **Nuke**: +3 shader bytecodes (`0E2B02F7`) only. Nuke does **not** hang (it renders, missing roll sound).
- **Skate3Improved**: +15 shader bytecodes (`0E2B02F7`) **and** the EBX `eg_gesture_spookydance_smoke_flipbook`
  with its two `78791C75` resources (`_sim`, `_spawn`).

**Déduit:** since Nuke drops shaders without hanging, missing shader bytecodes alone do not hang the sim loop. The one
distinguishing loss on Skate3Improved is the emitter graph `eg_gesture_spookydance_smoke_flipbook` (a "spookydance smoke"
gesture particle effect, absent on PS4). That is the strongest hang candidate: a map EBX imports it, the import dangles,
and the sim loop blocks resolving it at spawn (`pose sync: capture local 0` the whole session). The merge already leaves
out a mod-*added* EBX whose imports hit dropped files (`merge.cpp` ~2086), but this reference lives in the map's own
carried EBX, not an added one — so it still ships dangling. Fix direction: in the merge, neutralise a carried EBX import
that points at an asset absent on PS4 (null/stub it) so the sim does not block. To confirm before shipping.

## Candidate fix studied: inject a substitute emitter graph into the map (2026-11-26)

The least-risk fix that could unblock the sim is to make the dangling import resolve: clone a present PS4 emitter graph,
rewrite its `fileGuid` to the one the map imports, store it under the missing name, add it to the map's superbundle. The
pieces exist in the merge: `BundleAsset.guid` is the importing map's wanted `fileGuid` (available in the "lost EBX"
branch, `merge.cpp` ~1756); the EBX encoder `fb::ebx::write_document` ships console-proven; `store_copy` + an `E` /
`out_manifest.ebx` push is the injection path (`merge.cpp` ~2091).

**Blocker found:** the clone needs a present emitter graph to copy, and the only place a present one's bytes are
reachable with its name is an emitter graph the **map itself carries** (base-EBX branch, `merge.cpp` ~1748). The game
index (`gix`, `merge.cpp` ~714) stores only `name_key` (a hash), **not** names, so an arbitrary present emitter graph
cannot be found by name prefix. If Skate3Improved carries no present emitter graph beside the missing one, there is no
clone source and the fix cannot fire. Building it blind would also live in shared merge code (blast radius = every map),
not Skate3 alone.

**Gate result (lu, forced re-merge, 2026-11-26):** Skate3Improved carries many present emitter graphs, and the lost one
sits in a bundle that also carries present ones:

```
[362 s] 333-Skate_3_Improved: carries present emitter graph .../eg_control_pts_infinitelife_flapping_wildlife ...
[362 s] 333-Skate_3_Improved: carries present emitter graph .../eg_flipbook_dualaxis_supersphere_a ...
[362 s] 333-Skate_3_Improved: lost emitter graph effects/gestures/emittergraphs/eg_gesture_spookydance_smoke_flipbook
        (bundle dingolevel_reskate_skate3improved/behaviors/effects_2)
```

Over the whole re-merge only two `lost emitter graph` lines fire, both Skate3Improved's `eg_gesture_spookydance_smoke_flipbook`;
Mirage, Nuke, Bo2_Grind and bedroom log **zero** — so the fix below runs on Skate3's bundles alone.

**Fix (implemented, `merge.cpp`, to test):** in the bundle loop, collect the first present emitter graph the bundle
carries (`eg_clone_source`, its base `BundleFileInfo`) and each lost emitter graph (name + `BundleAsset.guid` + the map's
own `BundleFileInfo`). After the commit callback, for each lost one: read the clone source
(`fb::ebx::read_document(fb::decode_cas(base.read(*eg_clone_source)))`), set `doc.fileGuid` to the lost guid, re-encode
with `fb::ebx::write_document`, `store_copy` it into the bundle's archive, and push a `{ebx, lost name, guid}` asset to
`E` / `out_manifest.ebx`. The map's import now resolves to a valid emitter-graph partition (a different, present effect),
so the sim loop does not block. Guarded: only runs when a bundle has a lost emitter graph, and any exception leaves it
dangling as before. The substitute plays the wrong effect — acceptable; the goal is no hang. Needs a console test of
Skate3Improved (boot past load, skater spawns, no CE-34878-0).

## Validé console: the hang is fixed, a render crash now follows (2026-11-26, Skate3Improved, forced re-merge)

The substitute injected twice (`injected a substitute emitter graph for .../eg_gesture_spookydance_smoke_flipbook`).
The hang watchdog trap `e+0x1f15318` **no longer fires** — the sim loop passes the spawn-time dangling import. So the
emitter-graph substitute fixes the hang as designed.

The map now loads further and crashes in the **render** path instead:
```
rc2_null_guard: NULL resource descriptor #12..#16 ... caller e+0x9cc4a (rs_rc2_frame_prepare)
crash: signal 11 code 1 addr 0xc0 ... rip e+0x7575261 | calls e+0x74c3de5 e+0x7553bd8 e+0x7553707 e+0x7906dd8 ...
```
`e+0x7575261` (IDA `0x7975261`, `sub_7974E20`) is `vmovss xmm0, dword ptr [rax+0C0h]` with `rax == 0`: a float read at
+0xC0 of a NULL render object. `rc2_null_guard` (in `rs_rc2_frame_prepare`) caught 16 NULL descriptors in the command
list but this deref is a different, unguarded site. This is the separate missing-render-resources problem: Skate3Improved
loses 15 PC-only shader bytecodes (`0E2B02F7`, see `mods_custom_map_render.md`), so a material/instance it needs is NULL.
Next lead: see whether `sub_7974E20` can skip the effect when its object is NULL, or whether the missing shaders must be
supplied. The hang fix itself (`merge.cpp`) stays.

## Validé console: a second, in-gameplay hang (2026-11-27, Skate3Improved, build 89ec562)

After the render crash was guarded (the map now renders — MeshSet grows 136 → 2734, 0 mesh dropped), Skate3Improved
**plays for 1026 s** and then the hang watchdog fires again, same trap, same suspect:
```
crash: signal 11 code 1 addr 0x0 ... rip e+0x1f15318 ... thread 0x880f4f6c0
crash: hang watchdog, suspect thread 0x1db20 'GameSimulationLoop' (pthread 0x880f55540)
```
This is a **different hang** from the load-time one the emitter-graph substitute fixed: the skater spawned
(`pose sync: capture local 38/129/150/151`), the map ran for 17 min, so it is not a spawn-time dangling import. The log
shows the onset: a `time_of_day` layer change (`unload layer 2` then `load layer 5`, the global lighting layer) at
`+937` s, then ~70 s of silence on the sim side while the render thread keeps running (`rc2_null_guard` count climbs
`#1025` → `#4097`), until the watchdog trips at `+1026` s. So the sim loop froze during a lighting-layer load mid-session.

Unlike the load hang, this is not a static merge drop (every Skate3Improved unique drop is already accounted for), so the
re-merge-diff method cannot locate it. It needs the hung thread's live backtrace at the freeze.

## Validé console: the suspect is not always GameSimulationLoop (2026-11-27, several maps, build 89ec562)

A later run (still the Nov-26 build) traps on a **different** thread:
```
crash: signal 11 ... rip e+0x1f15318 ... thread 0x880f4f6c0 | calls e+0x1759b12 e+0x12f364e e+0x4ce3988
slow tick: 2336 ms since the previous one (client state 13)
crash: hang watchdog, suspect thread 0x23c7b 'Job0' (pthread 0x880f511c0)
```
Here the suspect is `Job0` (a Frostbite job-system worker), and the client tick hitched only **2336 ms** — the sim thread
kept running while a job worker stalled. So the hung thread is not fixed (GameSimulationLoop one run, Job0 the next), and
a monitor keyed on the client tick would **not** catch a Job0 hang: the sim keeps ticking.

## hang_probe (cfg `hang_probe`, off by default): dump the hung thread at the watchdog trap

So instead of guessing which thread to watch, capture the thread the game itself blames, at the moment it traps. By the
time `rs_hang_report` runs, the suspect has been parked for the full watchdog threshold — exactly where it is stuck.
`src/core/crash.c`:

- `hang_suspect` (already on the crash path, run from the fault handler for the trap `e+0x1f15318`) finds the suspect's
  table entry and reads its pthread (`entry+8`). If `hang_probe` is armed it calls `hang_probe_capture(pthread)`.
- `hang_probe_capture` installs a SIGUSR1 (FreeBSD value **30**, not the toolchain header's Linux 10) handler, does
  `pthread_kill(pthread, 30)`, then `sceKernelUsleep(300000)` so the suspect's handler logs before the process dies.
- `hang_probe_handler` runs **on the suspect thread**, reads its own `ucontext` (rip, rsp, rbp) and walks the frame
  chain with the same `walk_frames`/`where` the crash dump uses, logging `hang backtrace: thread 0x… rip e+0x… | calls …`.
  Read-only: it only walks and logs. Works for whichever thread hung (GameSimulationLoop, Job0, …).

Off unless `cfg_enabled("hang_probe")`. **To arm:** enable the `hang_probe` config flag, load the map, play until the
watchdog fires, and read the `hang backtrace:` line — it names the function the hung thread waits in, so the fix can
target it without guessing. Risk acknowledged: `pthread_kill` from the crash (signal) context onto a parked thread;
mitigated by the config gate (off by default), the trap already having fired, and the one-shot capture.
