# Throwdown modes and local connection timeouts (1.29) — confidence `probable`

ReSkate: `Runtime/client_tick.cpp` `apply_throwdown_modes` and `apply_local_connection_timeouts` (both through
`change_named_setting`, run unconditionally from the client tick). Ported in `src/features/boot/engine_settings.c`,
same scheme as `boot_engine_settings.md` (class TypeInfo looked up in the settings registry, field offset read from the
checked field record). Config keys `throwdown_modes=1`, `local_timeouts=1`.

IDA `eboot_129.i64`, 2026-10-23. Module offset (`addr.h`) = IDA − `0x400000`. TypeInfos renamed `rs_<Class>_type`, records
commented `rs_ field record <site>`.

## How they were found

Each field name string has one xref, in its class's static initializer: `lea rax, "<Field>"`, then
`mov cs:<reg>, r14` (r14 = the class TypeInfo, set by `lea r14, <TypeInfo>` right after the class name) and
`mov cs:dword_…, <index>`. The TypeInfo is initialised with `lea rax, <TypeInfoData>; mov cs:<TypeInfo>, rax`.
TypeInfoData: `q[0] >> 48` size, `(q[5] >> 16) & 0xffff` field count, `q[7]` record array (module offset). Record
`i` = array + 24·i: `{u64 name hash, u64 offset, u64 field TypeInfo}`.

## Classes

| Class | TypeInfo IDA | `addr.h` | TypeInfoData IDA | size | fields | class name ref | game lookups (`rs_settings_lookup`) |
|---|---|---|---|---|---|---|---|
| DingoThrowdownSettings | `0xca9c270` | `ADDR_THROWDOWN_SETTINGS_TYPE` `0xc69c270` | `0xc5d2f40` | `0x40` | 20 | `0x301d415` | none by TypeInfo (the game reads it by name, group `"DingoThrowdowns"` from vtable method `0x3005c30`) |
| DingoOnlineSettings | `0xca80dd0` | `ADDR_ONLINE_SETTINGS_TYPE` `0xc680dd0` | `0xc5a0740` | `0x300` | 101 | `0x2e69429` | `0x1f24c4d`, `0x1f6de95`, … |
| ClientSettings | `0xcc0a458` | `ADDR_CLIENT_SETTINGS_TYPE` `0xc80a458` | `0xc69c470` | `0x188` | 66 | `0x612f3ad` | `0x54f7cd`, `0x3144404`, … |
| ServerSettings | `0xcc0cfc0` | `ADDR_SERVER_SETTINGS_TYPE` `0xc80cfc0` | `0xc69f950` | `0x170` | 50 | `0x6140112` | `0x54eb5c`, `0x54f80d`, … |

## Field records (`ADDR_SITES`, 16 bytes checked: hash then offset)

| Site | Field (index) | record `addr.h` | hash | offset | type | written |
|---|---|---|---|---|---|---|
| `setting_throwdown_enable_spot_battle` | EnableSpotBattle (14) | `0xba3a2f0` | `0x96f53287` | `0x37` | bool | 1 |
| `setting_throwdown_enable_skate` | EnableSKATE (15) | `0xba3a308` | `0x9a65dabd` | `0x36` | bool | 1 |
| `setting_throwdown_enable_advanced_parameters` | EnableAdvancedParameters (1) | `0xba3a1b8` | `0x9201e0ee` | `0x34` | bool | 1 |
| `setting_throwdown_queue_start_timer` | QueueStartTimer (18) | `0xba3a350` | `0x5187baf6` | `0x20` | float | 1.0 |
| `setting_online_inactivity_timeout_enabled` | DingoOnline.InactivityTimeOutEnabled (55) | `0xba18bd8` | `0xca212533` | `0x2e3` | bool | 0 |
| `setting_client_ingame_timeout` | Client.IngameTimeout (47) | `0xbbea438` | `0x06505d47` | `0x134` | float | -1 |
| `setting_server_ingame_timeout` | Server.IngameTimeout (21) | `0xbbee7b8` | `0x06505d47` | `0x130` | float | -1 |

Check: `IngameTimeout` has the same hash in ClientSettings and ServerSettings (same name, same hash, as `Enable` in
`boot_engine_settings.md`). Field types: bool `0xc8b6960` (`ADDR_BOOL_TYPE`), float `0xc8b6980` (`ADDR_FLOAT_TYPE`);
the plugin reads the type from the record at run time (relocated or not) and refuses an entry whose type is neither.

## Open points

- DingoThrowdownSettings is never looked up by TypeInfo in the code: whether the registry's type map holds it is not
  proven. If `rs_settings_lookup` returns 0, the plugin logs nothing for these four entries (no "engine settings
  (throwdown_modes)" line in the log = not found).
- Whether the PS4 throwdown picker then shows S.K.A.T.E. and Spot Battle, and whether a throwdown starts offline
  (ReSkate also needs `native_throwdowns`, not ported): console test.
- Not validated on console.
