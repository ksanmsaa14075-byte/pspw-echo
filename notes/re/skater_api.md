# Skater API and game speed (1.29) — confidence `probable`

`src/features/skater/skater_api.{h,c}`: one entry point for the SKATER page. No Bail (`skater_no_bail.md`) and noclip
(`skater_noclip.md`) are forwarded, nothing new mapped for them. New: game speed and the simulation clock readout.

ReSkate: `Extension/Skater/game_speed.cpp` (`SlowMotion::set`): writes `SimulationTime.ForceSimRate`, `MaxSimFps`
and `TimeScale` through the named settings, then the skater's step length. Ported here: **TimeScale only**, slow motion
(0.1..1 × the value found; 1 gives the found value back), released in an online session as ReSkate does. The sim rate and
step length are not changed: slow motion has the same steps on a slower clock (fewer per second), possibly choppier than ReSkate.

IDA `eboot_129.i64`, 2026-10-23. Module offset = IDA − `0x400000`. Same scheme as `boot_engine_settings.md`.

| item | IDA | `addr.h` | proof |
|---|---|---|---|
| SimulationTimeSettings TypeInfo | `0xca04ce0` | `ADDR_SIMULATION_TIME_SETTINGS_TYPE` `0xc604ce0` | static init `0x1bc61ee` (`mov cs:qword_CA04CE0, rax`, data `0xc50f278`) before the class name `"SimulationTimeSettings"` (`0x1bc62c7`); size `0x40`, 9 fields; looked up by the game through `rs_settings_lookup` at `0x5c5577` (cache `qword_C80E2E8`) |
| `setting_sim_max_fps` | record `0xbd51878` | `0xb951878` | field 1 `"MaxSimFps"` (`0x1bc6360`): hash `0x29933bd6`, offset `0x24`, float TypeInfo `0xc8b6980` |
| `setting_sim_force_rate` | record `0xbd51890` | `0xb951890` | field 2 `"ForceSimRate"`: hash `0x34d488b5`, offset `0x34`, int TypeInfo `0xc8b68d8`; the game divides by it (`0x5c554e`: `1000 / [rcx+34h]`) |
| `setting_sim_time_scale` | record `0xbd518f0` | `0xb9518f0` | field 6 `"TimeScale"` (`0x1bc64dc`): hash `0x7154cf22`, offset `0x2c`, float TypeInfo (same as ForceDeltaTime, a float per the game's `"SimulationTime.ForceDeltaTime 0.0333f"` command string) |

Field TypeInfos: `0xc8b6980` float, `0xc8b68d8` int32 (deduced from use, as above).

## Open points

- Not tested on console. Whether the clock reads TimeScale every frame: `sub_5C5340` copies `[settings+0x2c]` at `0x5c552f`;
  ReSkate changes it at runtime with an effect, so it is expected to be read again, not checked here.
- Speed-up (> 1) is refused, as in ReSkate.
