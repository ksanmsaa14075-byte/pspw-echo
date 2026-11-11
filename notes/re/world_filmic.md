# World Filmic component: chromatic aberration tracking and property setter (1.29) — confidence `probable`, not tested on console

- Reference: `Extension/Rendering/local_graphics_controls.cpp` (`graphics_filmic_update`, `pp_chromatic`),
  `Extension/World/local_world_controls.{h,cpp}` (the environment tracking, here kind 3), `Engine/Game/Build/20260929/graphics_controls.h`
  (`filmic_vtable`, the Filmic.ChromaticAberration / Filmic.Vignette bindings).
- Plugin: `src/features/world/fog.c` (kind `K_FILMIC`, config key `filmic`, default 1), menu MAP > TIME OF DAY > POST PROCESSING,
  row "Chromatic aberration" (LEVEL'S OWN / OFF / ON, `pp_chromatic` in menu.ini). Same method and layout as `world_fog.md`
  and `world_atmosphere.md`.
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`). Renamed in IDA with the `rs_` prefix.

## How it was found

The previous attempt (`world_post_processing.md`) looked at the string `ChromaticAberrationEnable` and stopped there. The
hash route works: ReSkate binds `Filmic.ChromaticAberration` to the property id `0x2ae38bab` (djb33-xor, as fog's fields). Searching the
executable segments for that immediate gives one hash switch, `rs_filmic_data_set_field` (IDA `0x9c5d920`): `0x2ae38bab` stores
a byte at cache `+0x55` (component `+0x95`) and ORs bit 2 into the `u32` mask at cache `+0x1c` (component `+0x5c`); the vignette
case `0x028a3397` stores at component `+0x97` with bit `0x100`; the mask id `0xd421d5af` writes the mask. All equal to PC.
Its single caller is the component's property setter (the fog prologue with the cache at `c+0x40`). Searching segment 2 for the
setter's module offset gives the vtable (hit − 0x20); the create function is the only code xref of that vtable; its RELRO factory
slot was found by searching segment 2 for the create function's module offset.

## Addresses

| Item | IDA ea | `addr.h` | Evidence |
|---|---|---|---|
| `rs_filmic_component_property` | `0x9be13c0` | site `filmic_property` `0x97e13c0` | `rs_filmic_data_set_field([c+8], c+0x40, id, value)` |
| `rs_filmic_data_set_field` | `0x9c5d920` | (not hooked) | the hash switch above |
| `rs_filmic_component_vtable` | `0xc1f2150` | `ADDR_FILMIC_VTABLE` `0xbdf2150` | stored by `rs_filmic_component_create`; +8 dtor, +0x10 deleting dtor, +0x20 property |
| `rs_filmic_component_dtor` | `0x9be1350` | site `filmic_dtor` `0x97e1350`, slot +8 | sets the base vtable, releases `+0x28` (fog's shape) |
| `rs_filmic_component_deleting_dtor` | `0x9be1380` | site `filmic_deleting_dtor` `0x97e1380`, slot +0x10 | same, then `operator delete` |
| `rs_filmic_component_create` | `0x9bf0c20` | site `filmic_create` `0x97f0c20` | same prologue and shape as `rs_fog_component_create`; only code xref of the vtable |
| filmic factory slot | `0xc1f6e70` | `ADDR_FILMIC_FACTORY_CREATE_SLOT` `0xbdf6e70` | factory vtable `0xc1f6e68` +8 |

First 16 bytes checked before each slot swap (read 2026-11-11):

- `filmic_create`: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec`
- `filmic_dtor`: `55 48 89 e5 53 50 48 8d 05 13 3a 61 02 48 89 fb`
- `filmic_deleting_dtor`: `55 48 89 e5 53 50 48 8d 05 e3 39 61 02 48 89 fb`
- `filmic_property`: `55 48 89 e5 41 57 41 56 53 50 48 89 fb 48 8b 7f`

## Field and override mask

| Field | Hash | Offset | Size | Mask (component) | Bit |
|---|---|---|---|---|---|
| Filmic.ChromaticAberration | `0x2ae38bab` | `0x95` | 1 | `u32 0x5c` | `0x2` |

(Vignette, `0x028a3397` at `0x97`, bit `0x100`, is also in this component; the plugin keeps using the GlobalPostProcessSettings
route of `world_post_processing.md` for vignette and grain.) Mask property id `0xd421d5af`, one group, as PC.

Plugin choice (`filmic_choice`): `pp_chromatic` 1 writes 0, 2 writes 1, 0 asks nothing. Same ownership model as ReSkate: a
value the game rewrites becomes the new original.

## Not done

- ReSkate also filters the `DingoVideoFilterRenderPass` mask (`+0x890`): a PC-only render pass, nothing to port.
- The renderer may draw the fringe from a different flag than the component's byte; only the console test settles it.
