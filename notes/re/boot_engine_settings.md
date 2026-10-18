# Engine settings switched off offline (1.29) — confidence `probable`

- Reference: `reference/ReSkate/Runtime/client_tick.cpp` `apply_performance_settings` (sets 13 named settings through
  `change_named_setting`, `Extension/Settings/named_settings.cpp`, generic over the reflection registry).
- Ported part (`offline_settings=1`, `src/features/boot/engine_settings.c`): telemetry, EA error reports and the three
  in-game advertising switches. Left out: `PerformanceTracker.*` (no PS4 code looks its settings object up: the 5 xrefs to
  its TypeInfo `0xcc20088` are all in its static initializer `0x6269ffd..0x626a136`), and
  `EcsWorldTransform.ParallelWorldTransformUpdateJobCount` (PC thread-count tuning).
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`). TypeInfos renamed `rs_<Class>_type`,
  field records commented `rs_ field record <site>`.

## How a settings class is laid out (same scheme as `skater_slot_override.md`)

- Each class has a static initializer: `lea rax, <TypeInfoData>; mov cs:<TypeInfo>, rax` right before the class name
  string, then one `{name, index}` registration per field (`lea rax, "<Field>"` … `mov cs:dword_…, <index>`).
- TypeInfoData: `q[0] >> 48` = object size; `(q[5] >> 16) & 0xffff` = field count; `q[7]` = field record array. Pointers
  stored inside the data are **module offsets** (relocations not applied in IDA): IDA address = value + `0x400000`.
- Field record: 24 bytes `{u64 name hash, u64 offset, u64 field TypeInfo}`, in index order. Check: `DelMarGameSettings`
  index 20 `ShowPrototypeCASSlots` → record offset `0x78`, the known value. Same name ⇒ same hash in every class
  (`Enable` `0xc8b48fa3` in both DingoSkaterLoadoutSettings and DingoTelemetrySettings, `AdTechEnable` `0xe9380c23` in two classes).
  All fields below have the bool TypeInfo (module `0xc8b6960`).
- Every class but PerformanceTracker is looked up by the game through `rs_settings_lookup` (`lea rsi, <TypeInfo>` then
  `call 0x1b4d340`): Telemetry `0x547fee`, AdTech `0x5d0d8e`, AdTechService `0x5d099c`, DingoAdTech `0x365dae7`,
  EadpErrorsData `0x4bb059f` (first hits). `rs_settings_lookup` returns 0 for an unregistered type and leaves the cache alone.

## Classes (`addr.h` `ADDR_*_SETTINGS_TYPE`)

| Class | TypeInfo IDA | `addr.h` | TypeInfoData IDA | size | fields | name string ref |
|---|---|---|---|---|---|---|
| DingoTelemetrySettings | `0xca4a1d0` | `0xc64a1d0` | `0xc552ba8` | `0x40` | 13 | `0x29fc2a1` |
| EadpErrorsDataSettings | `0xcac97a8` | `0xc6c97a8` | `0xc5f9258` | `0xf0` | 70 | `0x4bbea24` |
| AdTechSettings | `0xc81bca8` | `0xc41bca8` | `0xc414b60` | `0x50` | 20 | `0x624aaa` |
| AdTechServiceSettings | `0xc81b900` | `0xc41b900` | `0xc414a68` | `0xd8` | 24 | `0x6241eb` |
| DingoAdTechSettings | `0xca3f200` | `0xc63f200` | `0xc541ab0` | `0x50` | 10 | `0x2942793` |

## Field records (`ADDR_SITES`, 16 bytes checked: hash then offset)

| Site | Field (index) | record `addr.h` | hash | offset | written |
|---|---|---|---|---|---|
| `setting_telemetry_enable` | DingoTelemetry.Enable (0) | `0xb9d81d0` | `0xc8b48fa3` | `0x33` | 0 |
| `setting_telemetry_cpu_benchmark` | EnableCPUBenchmark (4) | `0xb9d8230` | `0x87e3fb8b` | `0x37` | 0 |
| `setting_telemetry_performance_events` | EnablePerformanceEvents (8) | `0xb9d8290` | `0x9657a665` | `0x32` | 0 |
| `setting_telemetry_player_tick_events` | EnablePlayerTickEvents (9) | `0xb9d82a8` | `0x3b1bac0c` | `0x36` | 0 |
| `setting_eadp_report_crashes` | EadpErrorsData.EnableReportCrashes (7) | `0xbaf1f68` | `0x31c6be98` | `0xd7` | 0 |
| `setting_eadp_disable_all_events` | DisableAllEventsReporting (24) | `0xbaf2100` | `0xfda78b06` | `0xc9` | 1 |
| `setting_eadp_auto_send_persisted` | AutoSendEventFromPersistence (46) | `0xbaf2310` | `0xd23cae02` | `0xc2` | 0 |
| `setting_adtech_enable` | AdTech.AdTechEnable (0) | `0xb80fe20` | `0xe9380c23` | `0x42` | 0 |
| `setting_adtech_service_enable` | AdTechService.AdTechEnable (0) | `0xb80fb70` | `0xe9380c23` | `0xd1` | 0 |
| `setting_dingo_adtech_enable` | DingoAdTech.EnableAdTech (0) | `0xb9ca570` | `0x7cdccc6d` | `0x49` | 0 |

The plugin reads the offset from the checked record, so no field offset is written in the code. AdTech's class name is
`AdTechSettings` while ReSkate writes `AdTech.AdTechEnable`: the group name (`"AdTech"`) is the class name without
`Settings`, as for the other groups. EadpErrorsData's group is resolved by name in `0x4bbce30` (`sub_1B4B490(registry,
"EadpErrorsData")` then `"EadpErrorsDataSettings"`).

## Open points

- Written from the client tick (every 32 ticks, again if the game puts a value back), like ReSkate's retry from its own
  tick. A system that copied its switch at construction keeps the old value: the effect is not observable without a test.
- Not validated on console.
