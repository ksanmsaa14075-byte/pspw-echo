# World sky and wind: SkyComponent / WindComponent tracking and property setters (1.29) — confidence `probable`, not tested on console

- Reference: `Extension/World/local_world_controls.{h,cpp}` (`environment_construct<1|2>`, `environment_destroy<1|2>`),
  `Extension/World/local_atmosphere_controls.cpp` (`submit`, `apply_atmosphere_controls`), `Extension/World/atmosphere_menu.cpp`
  (generic Sky / Wind rows), `Engine/Game/Build/20260929/world_controls.h` (`world_control_sites[3..5]` sky, `[6..8]` wind;
  `environment_vtables[1]` PC `0x67d97c8`, `[2]` PC `0x67da5a8`), `Engine/Game/Build/20260929/atmosphere.h` (Sky.* / Wind.* bindings).
- Plugin: `src/features/world/fog.c` (the fog engine, now per kind; `atmosphere=1`, default 0), menu MAP > TIME AND WEATHER >
  SKY AND WIND. Same method and layout as `world_fog.md`.
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`). Renamed in IDA with the `rs_` prefix.

## How it was found

The field hashes of ReSkate's `atmosphere.h` (djb33-xor, as fog) appear as immediates in two hash switches besides fog's:
`rs_sky_data_set_field` (IDA `0x9c20950`, `0x9aff5c27` LuminanceScale, `0x801c6248` SunSize, cloud fields, mask ids
`0xd421d5af - g` for g = 0..3) and `rs_wind_data_set_field` (IDA `0x9c26290`, the ten Wind fields and mask id `0xd421d5af`).
Each has a single caller, the component's property setter, whose prologue is the fog one with the cache at `c+0x40` (sky) or
`c+0x38` (wind), as PC `0x52c3bd0` (`lea rdx,[rcx+40h]`) and `0x52c5bf0` (`lea rdx,[rcx+38h]`). Searching segment 2 for the
setter's module offset gives the vtable (hit − 0x20); the create functions are the only code xrefs of each vtable and store
it just after filling the cache (`sub_9C19620` sky, `sub_9C254B0` wind), as `rs_fog_component_create`; their RELRO factory
slots were found by searching segment 2 for their module offsets.

## Addresses

| Item | IDA ea | `addr.h` | Evidence |
|---|---|---|---|
| `rs_sky_component_property` | `0x9bde800` | site `sky_property` `0x97de800` | `rs_sky_data_set_field([c+8], c+0x40, id, value)`, then pushes to the renderer with handle `u16 [c+0x30]` if the dirty dwords +0x230/+0x244/+0x264/+0x2c4 are set |
| `rs_sky_component_vtable` | `0xc1f1670` | `ADDR_SKY_VTABLE` `0xbdf1670` | stored by `rs_sky_component_create` at `0x9bed946`; +8 dtor, +0x10 deleting dtor, +0x20 property |
| `rs_sky_component_dtor` | `0x9bde7d0` | site `sky_dtor` `0x97de7d0`, slot +8 | `jmp 0x9beb980` (5-byte tail jump) |
| `rs_sky_component_deleting_dtor` | `0x9bde7e0` | site `sky_deleting_dtor` `0x97de7e0`, slot +0x10 | `call 0x9beb980`, then `operator delete` |
| `rs_sky_component_create` | `0x9bed760` | site `sky_create` `0x97ed760` | same prologue and shape as `rs_fog_component_create`; only RELRO xref |
| sky factory slot | `0xc1f6990` | `ADDR_SKY_FACTORY_CREATE_SLOT` `0xbdf6990` | factory vtable `0xc1f6988` +8 |
| `rs_wind_component_property` | `0x9be01a0` | site `wind_property` `0x97e01a0` | `rs_wind_data_set_field([c+8], c+0x38, id, value)`, pushes if `u16 [c+0x60]` != 0, then clears it; handle `u16 [c+0x30]` |
| `rs_wind_component_vtable` | `0xc1f1cc8` | `ADDR_WIND_VTABLE` `0xbdf1cc8` | stored by `rs_wind_component_create` at `0x9bef8d3` |
| `rs_wind_component_dtor` | `0x9be0130` | site `wind_dtor` `0x97e0130`, slot +8 | sets the base vtable, releases +0x28 (fog's shape) |
| `rs_wind_component_deleting_dtor` | `0x9be0160` | site `wind_deleting_dtor` `0x97e0160`, slot +0x10 | same, then `operator delete` |
| `rs_wind_component_create` | `0x9bef6e0` | site `wind_create` `0x97ef6e0` | same shape as fog's; only RELRO xref |
| wind factory slot | `0xc1f6c68` | `ADDR_WIND_FACTORY_CREATE_SLOT` `0xbdf6c68` | factory vtable `0xc1f6c60` +8 |

The bytes checked before each slot swap are in `addr.h` (sites `sky_*`, `wind_*`, 5 to 30 bytes, read 2026-11-01). First 16:

- `sky_create` / `wind_create`: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec`
- `sky_dtor`: `e9 ab d1 00 00` (5 bytes only, then padding)
- `sky_deleting_dtor`: `55 48 89 e5 53 50 48 89 fb e8 92 d1 00 00 48 89`
- `sky_property`: `55 48 89 e5 41 57 41 56 53 50 48 89 fb 48 8b 7f`
- `wind_dtor`: `55 48 89 e5 53 50 48 8d 05 ab 47 61 02 48 89 fb`
- `wind_deleting_dtor`: `55 48 89 e5 53 50 48 8d 05 7b 47 61 02 48 89 fb`
- `wind_property`: `55 48 89 e5 41 57 41 56 53 50 48 89 fb 48 8b 7f`

## Fields and override masks

Read in the two set_field switches (component offset = cache offset + 0x40 sky / + 0x38 wind). All equal to PC `atmosphere.h`.

| Field | Hash | Offset | Size | Mask (component) | Bit |
|---|---|---|---|---|---|
| Sky.LuminanceScale | `0x9aff5c27` | `0x190` | 4 | `0x1f0` (group 0) | `0x40` |
| Sky.SunSize | `0x801c6248` | `0x208` | 4 | `0x1f0` | `0x1000` |
| Sky.CloudLayer1Speed | `0xb661eb21` | `0x1f4` | 4 | `0x290` (group 1) | `0x10` |
| Sky.CloudLayer2Speed | `0xab23bbc2` | `0x1c8` | 4 | `0x290` | `0x40000` |
| Sky.CloudLayer1AlphaMul | `0x717edc66` | `0x200` | 4 | `0x290` | `0x200` |
| Sky.CloudLayer2AlphaMul | `0x6e2608e5` | `0x2a4` | 4 | `0x290` | `0x800000` |
| Wind.WindStrength | `0xe0a01ad4` | `0x5c` | 4 | `u16 0x62` | `0x4` |
| Wind.TurbulenceMultiplier | `0xbff3190b` | `0x4c` | 4 | `u16 0x62` | `0x100` |

Sky mask ids `0xd421d5af - g` write groups 0..3 at `0x1f0`, `0x290`, `0x1e0`, `0x298`. Wind has one group, a `u16` at
`0x62`, written by `0xd421d5af`; each wind field set also ORs `0x400` into the dirty `u16` at `0x60`.

### More fields (added 2026-11-11, `probable`, not tested on console)

Read in the same two set_field switches; hash, component offset, mask group and bit all equal PC `atmosphere.h` (the Sky
cloud-2 tile factor is `0x1f8`, as PC: its store is `rsi+0x1b8` in the cache). The menu exposes each as a multiplier (x0..5) of
the level's value; Wind.WindDirection is an absolute angle in degrees (0..360, -1 the level's own) as ReSkate's `wind_direction`.

| Field | Hash | Offset | Mask group | Bit |
|---|---|---|---|---|
| Sky.SunScale | `0x83ae3355` | `0x220` | 0 | `0x2000` |
| Sky.CloudLayer1Altitude | `0x7ad9af56` | `0x2b0` | 1 | `0x2` |
| Sky.CloudLayer2Altitude | `0x775fd355` | `0x214` | 1 | `0x8000` |
| Sky.CloudLayer1Thickness | `0x81b98690` | `0x27c` | 1 | `0x4000` |
| Sky.CloudLayer2Thickness | `0x57d9b473` | `0x28c` | 1 | `0x10000000` |
| Sky.CloudLayer1TileFactor | `0x4412351f` | `0x248` | 1 | `0x4` |
| Sky.CloudLayer2TileFactor | `0x9dfca59c` | `0x1f8` | 1 | `0x10000` |
| Sky.CloudLayer1SunLightIntensity | `0x6c30401f` | `0x1d8` | 1 | `0x20` |
| Sky.CloudLayer2SunLightIntensity | `0x2eebddbc` | `0x1b0` | 1 | `0x80000` |
| Sky.CloudLayer1AmbientLightIntensity | `0x543001af` | `0x2d0` | 1 | `0x80` |
| Sky.CloudLayer2AmbientLightIntensity | `0x3a9a798c` | `0x20c` | 1 | `0x200000` |
| Wind.WindDirection | `0xbb9fa0d4` | `0x40` | 0 | `0x1` |
| Wind.WindDirectionVariationMultiplier | `0x1995362e` | `0x54` | 0 | `0x2` |
| Wind.WindVariationMultiplier | `0x5543330b` | `0x58` | 0 | `0x8` |
| Wind.WindVariationRateMultiplier | `0x9993e529` | `0x50` | 0 | `0x10` |
| Wind.WindMicroVariationMultiplier | `0x463725d1` | `0x38` | 0 | `0x20` |
| Wind.WindOscillationAmplitude | `0x62d41de3` | `0x48` | 0 | `0x40` |
| Wind.WindOscillationFrequency | `0x8b89cdfe` | `0x3c` | 0 | `0x80` |
| Wind.TurbulenceScale | `0x044bbbf8` | `0x44` | 0 | `0x200` |

Menu.ini keys: `sun_scale`, `cloud_altitude`, `cloud_thickness`, `cloud_tile`, `cloud_light`, `cloud_ambient`, `wind_variation`,
`wind_variation_rate`, `wind_micro`, `wind_osc_amplitude`, `wind_osc_frequency`, `wind_turb_scale`, `wind_dir_variation`,
`wind_direction`. `RS_VALUE_MAX` went from 64 to 128 in `src/core/config.c` for them.

## Not found / not done

- Colour grading: ReSkate has no colour grading control either.
- Chromatic aberration (Filmic component): found, `world_filmic.md`.
- Not ported: ReSkate's SkyType rule for LuminanceScale and the physical-atmosphere fields (`atmosphere.h` Sky entries beyond
  the table above); the menu shows multipliers only, no per-layer split.
