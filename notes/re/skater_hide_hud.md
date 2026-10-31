# Hide HUD (1.29) — confidence `validé console` (2026-10-31: SETTINGS > Hide game UI hides and gives back the HUD)

ReSkate `client_debug.cpp` `set_game_ui_hidden` / `debug_ui()`: writes byte `+0x4e` (`DrawEnable`) of the settings object cached at
`spawn::ui_settings` (`Build/20260929/client_source_spawn.h`, type `ui_settings_type` `0x77674d0`), gives the game's value back on show.

## PC reader (Skate.exe, objdump, 2026-10-27)

Only reader of the cache `0x147761aa0`: function `0x1443b4410` (`cmp byte [r15+0x100],0`; lookup `0x1418d6fa0(registry, 0x1477674d0, &cache)`;
`cmp byte [rax+0x4e],0` then a hash dispatch with the constants `0x67cde058`, `0x6eee20a6`, `0x1fdf393f`, `0x9920a45b`, `0x88207e6b`).

## PS4 equivalent (IDA `eboot_129.i64`, 2026-10-27)

- `rs_rime_ui_draw` IDA `0x7e32010` (was `sub_7E32010`, vtable-only, no direct caller): holds the same five constants
  (`find_bytes`: `0x7e32115`, `0x7e32b3a`, `0x7e32b68`), `if (*(a1+240)) return;` (PC `+0x100`), lookup
  `rs_settings_lookup(qword_C91B780, &qword_CDC95D0, &qword_CDB7A40)`, then `if (*(_BYTE *)(v7 + 78) && ...)` at `0x7e3209e`
  (`cmp byte ptr [rax+4Eh], 0`) gating the whole body, which fills a render command buffer (`a3[186]`, linear allocator). This is the
  per-frame Rime UI draw path.
- Settings class: TypeInfo `qword_CDC95D0` (`ADDR_RIME_SETTINGS_TYPE` `0xc9c95d0`), static init `sub_8212BD0` (`0x8219f17`),
  TypeInfoData `0xc7630b0` (size `0x50`, 10 fields, records at module `0xbcf8dc0`). Name `RimeSettings` (the string is used by
  `sub_8212BD0` `0x8219fe6` and `0x820ca50`); field names in the same string block `0xa791b37..`: FrameGraphParallelExecuteEnable,
  GpuMeshProcessing, TextMarkupConfigName, DefaultFontStyle, DefaultFontEffect, DefaultTextOverflowSettings, `DrawEnable`
  (`0xa791bca`, used by `sub_8212BD0` `0x821a1fb`), BatchLabelParse, FontConfiguration, ReferenceResolution.
- Field record 6 (site `setting_ui_draw`, module `0xbcf8e50`): `97 d0 48 37 00 00 00 00 4e 00 00 00 00 00 00 00` — hash `0x3748d097`,
  offset `0x4e`, bool TypeInfo `0xc8b6960`. Same offset as PC.
- Among all 17 functions referencing `qword_CDC95D0`, only `0x7e32010` touches `+0x4Eh]`.

## The wrong class (first attempt)

`UISettings` (static init `0x6274b60`, TypeInfo `qword_CC21D60`, DrawEnable record at module `0xbc02470`, offset `0x47`): its only two
lookups (`sub_61E6810` reads `+0x38` ProfileOptions, `sub_7E268D0` reads `+0x20` LoadScreenConfig) never read `+0x47`, so writing it
does nothing. The console log line "the game wrote DrawEnable back" was a bug of the diagnostic (logged on the take-over tick, before
the first write), not a rewrite by the game. That attempt also redefined `ADDR_UI_SETTINGS_TYPE` (DelMarUISettings) in `addr.h`.

## Plugin

`hud_tick` in `src/features/skater/skater_api.c` (client tick): `settings_object(ADDR_RIME_SETTINGS_TYPE)`, offset from the checked
record, writes 0 while hidden (rewritten if the game sets it again, logged 3 times), original value back on show.
Not tested on console. Risk: Rime may also draw the pause/main menus, which would be hidden too while the switch is on.
