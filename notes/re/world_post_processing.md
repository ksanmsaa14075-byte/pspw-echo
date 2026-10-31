# Post processing: GlobalPostProcessSettings (1.29) — confidence `validé console` (2026-10-31: MAP > POST PROCESSING, film grain and vignette off and back)

- Reference: `Extension/Rendering/local_graphics_controls.cpp` (`graphics_settings_update`: settings lookup of
  `GlobalPostProcessSettings`, bytes `+0x31e` FilmGrainEnable and `+0x352` VignetteEnable, then `DdcDirtyVersion` `+0x1a8` bumped
  so the renderer copies the settings again), `Engine/Game/Build/20260929/graphics_controls.h` (`post_process_settings_type`
  PC `0x76f54e8`, `film_grain_enable_field` `0x8407cb8`, `vignette_enable_field` `0x8407b80`, `ddc_dirty_version_field`
  `0x8408720`), menu `Extension/UI/Overlay/skate_menu_world.cpp` `graphics_page` (Film grain, Vignette, Chromatic aberration).
- Tool: IDA 9.4, `tools/ida/eboot_129.i64`, 2026-10-31. Module offset = IDA − `0x400000`.

## Addresses

| item | IDA | module offset | proof |
|---|---|---|---|
| `rs_GlobalPostProcessSettings_type` (TypeInfo pointer) | `qword_CD6B0E0` | `0xc96b0e0` | static init `sub_7BAB730` stores it (`0x7bae262 mov cs:qword_CD6B0E0, rax` after `lea rax, qword_C738628`) and uses the string `"GlobalPostProcessSettings"` (`0xa7577c3`, xref `0x7bae33b`); the same init uses `"VignetteEnable"` (`0x7baf2f8`), `"FilmGrainEnable"` (`0x7baf6d4`), `"DdcDirtyVersion"` (`0x7bb17c8`). 96 code xrefs (`lea rcx/rdi, qword_CD6B0E0` before settings lookups) |
| TypeInfoData | `0xc738628` | `0xc338628` | `da 91 8a de 63 00 60 03`: hash `0xde8a91da`, size `0x360` (u16 at +6); `+0x28` `10 00 b1 00` (177 fields); `+0x38` record array (module) `0xbcbd660` |
| FilmGrainEnable record | `0xc0bdc78` | `0xbcbdc78` | `ad a4 76 a9 00 00 00 00 1e 03 00 00 00 00 00 00` + type `0xc8b6960` (bool, the same bool TypeInfo as `skater_hide_hud.md`). Hash `0xa976a4ad` = ReSkate's, offset `0x31e` = PC's |
| VignetteEnable record | `0xc0bdb40` | `0xbcbdb40` | `dd 56 52 3b 00 00 00 00 52 03 00 00 00 00 00 00` + bool `0xc8b6960`. Hash `0x3b5256dd`, offset `0x352` = PC's |
| DdcDirtyVersion record | `0xc0be6e0` | `0xbcbe6e0` | `9a bb 76 e6 00 00 00 00 a8 01 00 00 00 00 00 00` + type `0xc8b68d8` (uint32). Hash `0xe676bb9a`, offset `0x1a8` = PC's |

Records are 0x18 bytes `{u32 hash, u32 0, u64 offset, u64 type (module)}`, the layout `setting_ui_draw` already checks.
The three hashes have other records too (other classes: `0xbdc59b8`, `0xbe1d538`, ... with small offsets); only the three
above sit in this class's array (`0xc0bd660` + n × 0x18).

Renamed in IDA: `rs_GlobalPostProcessSettings_type` with the `addr::` comment; comments on the three records.

## Not found / not ported

- Chromatic aberration: ReSkate filters the `DingoVideoFilterRenderPass` mask (`+0x890`) and the Filmic components
  (`filmic_vtable`, property setter). The PS4 string `ChromaticAberrationEnable` (`0xa572ad3`) is used by `sub_28FC620`
  (another class, the same one that names VignetteEnable / FilmGrainEnable at `0x28fd62c` / `0x28fdaec`: probably the
  Filmic component data). Not located: drop it from the first port.
- Whether the PS4 renderer re-reads the settings after a `DdcDirtyVersion` bump is not checked in the code (PC: the renderer
  settings service caches by that version). The console test settles it.

## Port (when done)

`settings_object(g_base + 0xc96b0e0, &cache)` as `hud_tick`; offsets from the three checked records (sites in `ADDR_SITES`
like `setting_ui_draw`); write the bool, then `+0x1a8` += 1. Keep the game's value to give back on "Level's own".
