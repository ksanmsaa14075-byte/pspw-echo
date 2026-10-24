# World fog: FogComponent tracking and property setter (1.29) — confidence `probable`, not tested on console

- Reference: `Extension/World/local_world_controls.{h,cpp}` (`environment_construct<0>`, `environment_destroy<0>`,
  `environment_choice` fields 0, 1, 8..11), `Extension/World/local_atmosphere_controls.cpp` (`submit`, `apply_atmosphere_controls`),
  `Engine/Game/Build/20260929/world_controls.h` (`world_control_sites[0..2]` PC `0x52c5d70` create, `0x52c5a20` destroy,
  `0x52c5630` property; `environment_vtables[0]` PC `0x67da3b8`), `Engine/Game/Build/20260929/atmosphere.h` (Fog.* bindings),
  `Extension/UI/Overlay/atmosphere_color.h` (colour scale 2500).
- Plugin: `src/features/world/fog.c` (`fog=1`, default 0), `fog_tick` from the client tick; menu MAP > TIME AND WEATHER > FOG.
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`). Renamed in IDA with the `rs_` prefix.

## How it was found

The type and field names are not in the eboot as strings. Field ids are djb33-xor hashes of the names (`h = h*33 ^ c`,
seed 5381): `"Enable"` = `0x8ba423e4`, `"HeightFogVisibilityRange"` = `0x7f3a9c6d`, the same values as ReSkate's `atmosphere.h`.
Searching the eboot for the immediates `0x79cf6d43` (FogDistanceMultiplier) and `0x7f3a9c6d` gives four functions; the one
with both and the mask ids `0xd421d5af` / `0xd421d5ae` is `rs_fog_data_set_field` (IDA `0x9c15dc0`), a switch on the hash
`(data, cache, u32 hash, const void *value)` (value NULL = the authored default). Its only caller is the vtable slot below.

## Addresses

| Item | IDA ea | `addr.h` | Evidence |
|---|---|---|---|
| `rs_fog_component_property` | `0x9bdfde0` | site `fog_property` `0x97dfde0` | `rs_fog_data_set_field([c+8], c+0x40, change->id, change->value)`, then pushes `c+0x40` to the renderer with handle `u16 [c+0x30]` if the dirty masks `+0x1a0/+0x218/+0x244` are set, and clears them. Same shape as PC `0x52c5630` (`mov r9,[rdx+8]; mov r8d,[rdx]; lea rdx,[rcx+40h]; mov rcx,[rcx+8]`) |
| `rs_fog_component_vtable` | `0xc1f1be0` | `ADDR_FOG_VTABLE` `0xbdf1be0` | written last by `rs_fog_component_create` (`0x9bef523`); slots: +0 type getter, +8 dtor, +0x10 deleting dtor, +0x20 property, +0x40 `rs_fog_component_init` (registers with the renderer, stores the handle at +0x30) |
| `rs_fog_component_dtor` | `0x9bdfd70` | site `fog_dtor` `0x97dfd70`, slot +8 | sets the base vtable `0xc1f4800`, releases +0x28, base dtor |
| `rs_fog_component_deleting_dtor` | `0x9bdfda0` | site `fog_deleting_dtor` `0x97dfda0`, slot +0x10 | same, then `operator delete` (PC destroy, slot +8) |
| `rs_fog_component_create` | `0x9bef130` | site `fog_create` `0x97ef130` | `(factory, info)`: allocates 656 bytes (factory vtable +0x48), fills the cache at +0x40 from the data (`sub_9C10F10`, also a Fog-hash switch), stores the vtable. No code xref: only RELRO `0xc1f6c00` |
| factory slot | `0xc1f6c00` | `ADDR_FOG_FACTORY_CREATE_SLOT` `0xbdf6c00` | `rs_fog_factory_vtable` `0xc1f6bf8` slot +8 (slot 0 nullsub) |

First 16 bytes:
- `rs_fog_component_create`: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec`
- `rs_fog_component_dtor`: `55 48 89 e5 53 50 48 8d 05 83 4a 61 02 48 89 fb`
- `rs_fog_component_deleting_dtor`: `55 48 89 e5 53 50 48 8d 05 53 4a 61 02 48 89 fb`
- `rs_fog_component_property`: `55 48 89 e5 41 57 41 56 53 50 48 89 fb 48 8b 7f`

## Layout (component offsets = cache offset + 0x40), each read in `rs_fog_data_set_field`

Identical to PC: cache at +0x40, override mask group 0 at +0x198 (`0xd421d5af` writes the dword at cache+0x158), group 1 at
+0x1dc (`0xd421d5ae`, cache+0x19c). Data at +8, render handle `u16` at +0x30.

| Field | hash | offset | size | mask |
|---|---|---|---|---|
| Fog.Enable | `0x8ba423e4` | `0x26b` | 1 | g0 `0x1` |
| Fog.Start | `0x0dc0efa5` | `0x1bc` | 4 | g0 `0x8` |
| Fog.End | `0x0b87a32a` | `0x1d0` | 4 | g0 `0x10` |
| Fog.FogColorEnable | `0x59dd7757` | `0x264` | 1 | g0 `0x200` |
| Fog.FogColor | `0x15926076` | `0x110` | 16 | g0 `0x400` |
| Fog.HeightFogVisibilityRange | `0x7f3a9c6d` | `0x1d4` | 4 | g0 `0x80000000` |
| Fog.HeightFogStart | `0x9d5b5d74` | `0x188` | 4 | g1 `0x1` |
| Fog.HeightFogEnd | `0x87c8f1fb` | `0x18c` | 4 | g1 `0x2` |

The PS4 setter sets the override bit itself for most fields (not for FogDistanceMultiplier); the plugin still sends the mask
property afterwards, as ReSkate's `submit`.

## Why `probable`

The class is identified only by the Fog field hashes it handles (FogDistanceMultiplier, HeightFog*, FogColor are fog-only
names); its TypeInfo record (`0xc7ed7c8`, through `qword_CF2B218`) holds no recognisable name hash. Not checked: which
threads create / destroy the components (the plugin locks), and whether server-side copies exist (skipped: render handle 0).

## Not ported

- ReSkate's full atmosphere list (about 80 Fog.* fields: scattering, participating media, volumetric shadows...) and its Sky
  and Wind groups. Same setter and layout, so each is one line in `addr.h` + `k_fields` once wanted.
- ReSkate applies only to the loaded map's visual environment (`visual_environments`, parent check); here every FogComponent
  with a render handle is changed.
- Choices are not saved (ReSkate keeps them in the profile).

## What the first run must tell

1. `fog: hooked` after turning on MAP > TIME AND WEATHER > FOG > Fog controls (or a `MISMATCH` line: nothing hooked).
2. After loading a map: `fog: N FogComponents tracked, M with a render handle`, M > 0.
3. Fog Off / On, distance x0.1 / x5, colour: visible change; no `not taken` line.
