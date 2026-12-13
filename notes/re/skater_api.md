# Skater API and game speed (1.29) — confidence `probable`

`src/features/skater/skater_api.{h,c}`: one entry point for the SKATER page. No Bail (`skater_no_bail.md`) and noclip
(`skater_noclip.md`) are forwarded, nothing new mapped for them. New: game speed and the simulation clock readout.

ReSkate: `Extension/Skater/game_speed.cpp` (`SlowMotion::set`): writes `SimulationTime.ForceSimRate`, `MaxSimFps`
and `TimeScale` through the named settings, then the skater's step length. Ported here as ReSkate (2026-12-13): during slow
motion (0.1..1), loop rate and MaxSimFps = round(loop's own rate / speed) (at most 1200), TimeScale = found × speed, the skater's
step = `step_seconds(rate)`; all back in reverse order at the end, released in an online session as ReSkate does.

Why (console log 2026-12-13, Hall of Meat): with TimeScale alone the game kept 33 ms steps on a clock ~3× slower, so the client
tick (one per step) went to ~110 ms for the whole slow motion: about 9 steps a second, choppy.

The loop takes ForceSimRate only when built (`render_fps60.md`), so the rate goes through its own setter
`game_loop_set_sim_rate` (also the setting, the loop timer and the physics step); the game puts its own rate back at state
changes, the tick sets it again.

IDA `eboot_129.i64`, 2026-10-23. Module offset = IDA − `0x400000`. Same scheme as `boot_engine_settings.md`.

| item | IDA | `addr.h` | proof |
|---|---|---|---|
| SimulationTimeSettings TypeInfo | `0xca04ce0` | `ADDR_SIMULATION_TIME_SETTINGS_TYPE` `0xc604ce0` | static init `0x1bc61ee` (`mov cs:qword_CA04CE0, rax`, data `0xc50f278`) before the class name `"SimulationTimeSettings"` (`0x1bc62c7`); size `0x40`, 9 fields; looked up by the game through `rs_settings_lookup` at `0x5c5577` (cache `qword_C80E2E8`) |
| `setting_sim_max_fps` | record `0xbd51878` | `0xb951878` | field 1 `"MaxSimFps"` (`0x1bc6360`): hash `0x29933bd6`, offset `0x24`, float TypeInfo `0xc8b6980` |
| `setting_sim_force_rate` | record `0xbd51890` | `0xb951890` | field 2 `"ForceSimRate"`: hash `0x34d488b5`, offset `0x34`, int TypeInfo `0xc8b68d8`; the game divides by it (`0x5c554e`: `1000 / [rcx+34h]`) |
| `setting_sim_time_scale` | record `0xbd518f0` | `0xb9518f0` | field 6 `"TimeScale"` (`0x1bc64dc`): hash `0x7154cf22`, offset `0x2c`, float TypeInfo (same as ForceDeltaTime, a float per the game's `"SimulationTime.ForceDeltaTime 0.0333f"` command string) |

Skater step length (ReSkate `skater_physics::step_length_address`: `core + body::core_step_input_offset` (PC `0x3c8`), then
`+ step_input_length_offset` (`0x20`)), IDA 2026-12-13:

| item | IDA | `addr.h` | proof |
|---|---|---|---|
| step input | `rs_skater_core_set_step_input` `0x862cb00` | `ADDR_CORE_STEP_INPUT` `0x3c8` | slot 0 of the derived core vtable `0xbc58c20` (`ADDR_SKATER_CORE_DERIVED_VTABLE`): `mov [rdi+3C8h], rsi; retn`; zeroed by `rs_skater_physics_core_ctor` (`0x8627273`) |
| step length | `0x862d0e7` in `sub_862CC00` (slot 6) | `ADDR_STEP_INPUT_SECONDS` `0x20` | `mov rcx,[rbx+3C8h]; mov rax,[rbx+3C0h]` (core context, `ADDR_CORE_CONTEXT`); `vmovss xmm0,[rcx+20h]; vmovss [rax+17CCh],xmm0`: into the context's step (`ADDR_CTX_DT`); also read at `0x8635c16` (`vmulss xmm0,xmm0,[rcx+20h]`) |

The core is the one the skeleton response hook (`physics_steps.c`, `bail_skeleton`) last saw stepping, checked against both
core vtables before each use. Same offsets as PC: confidence `probable`.

Field TypeInfos: `0xc8b6980` float, `0xc8b68d8` int32 (deduced from use, as above).

## Open points

- Not tested on console. Whether the clock reads TimeScale every frame: `sub_5C5340` copies `[settings+0x2c]` at `0x5c552f`;
  ReSkate changes it at runtime with an effect, so it is expected to be read again, not checked here.
- Speed-up (> 1) is refused, as in ReSkate.
- Not tested on console: whether the steps are smooth with the loop rate raised (one step a frame expected, as with fps60_sim
  at 60), and what reads MaxSimFps on PS4 (written as ReSkate does, not checked).
