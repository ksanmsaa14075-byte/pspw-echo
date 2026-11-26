# Render object built from GameRenderSettings (`qword_CDDB5E8`): overwritten during custom map play

## Crashes (lu, console logs, stamp `.9`)

- `t12`, Bo2_Grind, client state 12 (level load, after the `TOD_*` subworld references):
  `signal 10 code 3 addr 0x84ec9c3 rip e+0x80ec9c3 rdi 0x103fbf9700 rsi 0x0 rax 0x3b8492a33f7fff79 | calls e+0x620bd0f
  e+0x6209ed9 e+0x6209c53 e+0x62018f2 e+0x61fffd2 e+0x4ce3988`.
- `t16`, Mirage then the stock map DingoLevel_MPR, about 5 min later: `signal 10 code 3 rip e+0x76a3013
  rax 0xfffe3468e1c346c0 | calls e+0x7681a79 e+0x767001f e+0x77f508e e+0x76b1c14 e+0x771de9e e+0x84bdf95 e+0x620bd0f`.
  This is another site with another non-canonical pointer.

## IDA (1.29)

| IDA | first 16 bytes | role | confidence |
|---|---|---|---|
| `0x84EC9B0` (no function) | `48 8b 3d 31 ec 8e 04 48 85 ff 74 10 48 8b 07 40` | job body: `if (qword_CDDB5E8) qword_CDDB5E8->vtable[0x190/8](sil)` | sûr |
| `sub_98AC4F0` | `55 48 89 e5 53 50 48 8b 05 0b 1e f6 02 48 89 f3` | reads `GameRenderSettings`, calls the factory `off_C7756D8` with int `[settings+108]` and stores the result at `0x98AC52E` (`48 89 05 b3 f0 52 03` = `mov cs:qword_CDDB5E8, rax`) | sûr |
| `sub_98AB740` / `sub_6148C10` | `55 48 89 e5 41 57 41 56 53 50 8b 0d …` | the factory, set at runtime (`0x9888DC2`, `0x5473D6`): `rs_allocate(heap, 0x11660, 0x10)`, then `sub_98A3170` | sûr |
| `sub_98B68E0` | `55 48 89 e5 41 57 41 56 41 54 53 48 8b 0e 8b 15` | tears it down and writes 0 to it at `0x98B7151` | sûr |

`0x660BD09` (`call qword ptr [rbx+90h]` in `sub_660B970`, the first frame `e+0x620bd0f`) runs a job, and the job body is
the stub at `0x84EC9B0`. No code or data reference to `0x84EC9B0` was found (rip-relative lea, 4- or 8-byte immediate,
or call/jmp rel32). `ADDR_RENDER_OBJECT` = `0xC9DB5E8` (IDA − `0x400000`). No ReSkate `addr::` entry.

## What the crash shows

Lu: in `t12` the pointer is non-null (`rdi 0x103fbf9700`) and its first qword is `0x3b8492a33f7fff79`. Read as two
floats, that is `0.99999` and `0.00404`.

Déduit:
- the object was not freed through `sub_98B68E0`, which would have set the pointer to 0;
- its memory was overwritten by something that writes floats (a transform, a normal, a probe);
- the MPR crash after Mirage is probably the same family, so the cause is common to custom maps.

## Bo2's own `gamecore` layer (lu, host tools)

Bo2_Grind is the only map with its own `levels/game/dingolevel_reskate_bo2_grind/gamecore`. It is a smaller copy of the
game's `Levels/Game/BAM_LevelRoot/GameCore`:
- 8 `LightProbeVolumeData`, without the PbrBoxReflectionVolume or the ProbeHintVolume;
- resolutions of 4 to 8 probes per axis, `AutoComputeResolution 0`.

The type layouts are identical to the PS4 copy. Mirage has no such layer, so this lead alone does not explain the MPR crash.

## Diagnostic (`render_object_watch`, `src/runtime/diagnostics.c`)

Each client tick, it reads `qword_CDDB5E8`:
- it logs each new object with its vtable;
- once per object, when the vtable leaves the main module, it logs the time, the client state and 0x80 bytes before and
  at the object.

It only reads: nothing is hooked or patched. Confidence of the address: **sûr** (IDA). Not tested on the console.

## The overwriting value is a transform of Bo2's objects (lu, host tools, 2026-11-26)

Host search of the 8 bytes `79 ff 7f 3f a3 92 84 3b` in Bo2_Grind's own CAS (`defaultinstallpackage/cas_01.cas`,
every block decoded): 781 hits, all in the map's `levels/game/dingolevel_reskate_bo2_grind/default_NNN` EBX
(`LayerData`, `ObjectReferenceObjectData` instances, one hit every 208 bytes). There they are `right.x = 0.999992` and
`right.y = 0.0040458` of `BlueprintTransform`: most of the map's objects share this rotation.

Déduit: something writes the transform of a Bo2 object (a 16-byte aligned `LinearTransform`, `right` first) where the
render object starts. Either an array of transforms runs past its end into the render object, or the render object's
block was reused while the game still points to it. The watch never saw it at a tick (no "overwritten" line), so it
happens between the last tick and the crash.

Diagnostic: on a fault, the crash handler now dumps 0x100 bytes before and after `rdi`. An overflow from below shows
transforms before the object too; a reused block shows other data there.

## `t22` (Bo2_Grind, stamp `.12`): the dump around `rdi`

Lu (crash line 14482+ of `t22`): same `rip e+0x80ec9c3`, same `rdi 0x103fbf9700`. From `rdi − 0x100` to `rdi + 0x100`,
the memory is one array of 0x60-byte records, and `rdi` is the start of one of them (`rdi − 0xc0` and `rdi − 0x60` are
the two before it):

| offset | content |
|---|---|
| +0x00 | `right` (w 0), e.g. `1.0000 0.0040 -0.0000` or `-1.0000 -0.0040 0.0000` |
| +0x10 | `up` (w 0), `-0.0040 1.0000 -0.0067` |
| +0x20 | `forward` (w 0), `-0.0000 0.0067 1.0000` |
| +0x30 | translation (w `1.0f`), e.g. `99.61 2.82 43.38`, `108.71 2.80 35.54` |
| +0x40 | box min (w 0), `-3.4660 -0.0100 -3.3005` |
| +0x50 | box max (w 0), `3.3973 5.1680 3.3547` |

The five records before `rdi + 0xc0` share the box; the record at `rdi + 0xc0` has an identity rotation at
`81.32 2.76 46.51`. The box min bytes (`dc d2 5d c0 0a d7 23 bc e0 3a 53 c0`) are not in Bo2's own CAS (host search
of `defaultinstallpackage/cas_01.cas`, every block decoded), and they differ in the last bits from record to record
(`dc`, `de`, `e4`, `e6`, `ef d2 5d c0`).

Déduit, **à vérifier**:
- a runtime array of {LinearTransform, local box} per instance of one Bo2 object (about 6.9 × 5.2 × 6.7 m), computed
  by the game, not read as is from the map's data;
- 781 records of 0x60 bytes would be 0x124e0 bytes, about the render object's 0x11660: an array of all the map's
  instances of that object could cover the whole block.

The writer is not found yet. IDA: 27 functions have an `add r64, 60h` and xmm stores at +0x30, +0x40 and +0x50 of
one base; none is identified as the writer.

Diagnostic (crash handler, `transform_run` in `src/core/crash.c`): when `rdi` is such a record, it walks the run of
records down and up (stride 0x60, w pattern `0 0 0 1.0f 0 0`, at most 0x4000 each way) and logs its start, end and
count, with 0x40 bytes before the first record (the block's allocator header) and after the last. A run that starts
below the render object's block is an overflow; a run that starts at the block is a block handed out twice.
