# Hide HUD (1.29) — confidence `probable`

ReSkate `client_debug.cpp` `set_game_ui_hidden`: writes the UI settings object's byte `+0x4e` (`DrawEnable`), `Build/20260929/client_source_spawn.h`
(`ui_settings`, `ui_settings_vtable`). PS4 (IDA `eboot_129.i64`, 2026-10-27): class `UISettings` (the second one, with `DrawEnable`), static init
`0x6274b60`, TypeInfo `qword_CC21D60` (`ADDR_UI_SETTINGS_TYPE` `0xc821d60`), TypeInfoData `0xc6b4690` (size `0x50`, 10 fields), field records at
`0xbc02440`. Registration order: ProfileOptions, Language, DrawEnable (2), EnableJobs, ScaleformSafeMode, Localization, FontConfiguration, LoadScreenConfig,
AllowSlowTextureLoadingPath, AllowLayerNameAccess; record 2 = hash `0x20003748d097`, offset `0x47`, bool TypeInfo `0xc8b6960` (site `setting_ui_draw`
`0xbc02470`). PC `+0x4e` against PS4 `+0x47`: layout differs, the offset is read from the checked record.
Object found through `settings_object` (registry lookup). Plugin: `rs_skater_set_hud_hidden` / `hud_tick` in `skater_api.c`, original value given back.
Not tested on console; the other UISettings (`0x2e90f80`) is a different class with the same name.
