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

## Gameplay settings switches (ReSkate `Extension/Settings/gameplay_settings_override.cpp`)

ReSkate's overlay turns these groups on (each field written 1); here each group is a config key, **off by default** as in
ReSkate. Each field record was found by searching its `{u64 name hash, u64 offset}` pair (hash and offset from ReSkate's
`gameplay_settings_internal.h`): each pair is unique in the eboot, its offset equals ReSkate's and its field TypeInfo is
the bool one (`0xc8b6960`).

New classes (TypeInfo found as above: `lea rax, <TypeInfoData>; mov cs:<TypeInfo>, rax`, TypeInfoData `q[7]` = the
record array; the method gives back the known DingoProgression/DingoAdvance TypeInfos):

| Class | TypeInfo IDA | `addr.h` | TypeInfoData IDA | size | fields | lookup |
|---|---|---|---|---|---|---|
| DingoActivitySettings | `0xca9b7b0` | `0xc69b7b0` | `0xc5d2b60` | `0x98` | 54 | inline map at registry `+0xc8`/`+0xd0` and `sub_1B4D270`, the same map as `rs_settings_lookup` |
| PlayerProgressionSystemSettings | `0xca82f20` | `0xc682f20` | `0xc5a5f68` | `0x30` | 3 | `rs_settings_lookup`, 11 sites (first `0x252272d`) |
| DelMarUISettings | `0xca97768` | `0xc697768` | `0xc5cab68` | `0xb8` | 79 | `rs_settings_lookup`, 11 sites (first `0x1f587fe`) |

Sizes match ReSkate's `type_specs`. Records (IDA ea = `addr.h` + `0x400000`), value written 1:

| Key | Site | Class.Field | record `addr.h` | hash | offset |
|---|---|---|---|---|---|
| `gameplay_activities` | `setting_force_all_activities_enabled` | DingoActivity.ForceAllActivitiesEnabled | `0xba399d0` | `0xa6b42b0c` | `0x72` |
| `gameplay_activities` | `setting_use_dev_enabled_activities` | DingoActivity.UseDevEnabledActivities | `0xba39a00` | `0xf6b26249` | `0x86` |
| `gameplay_activities` | `setting_enable_quest_system` | DingoActivity.EnableQuestSystem | `0xba39a90` | `0xbf0371a9` | `0x73` |
| `gameplay_activities` | `setting_enable_action_system` | DingoActivity.EnableActionSystem | `0xba39bb0` | `0x75f7696e` | `0x83` |
| `gameplay_activities` | `setting_enable_narrative` | DingoActivity.EnableNarrative | `0xba39c88` | `0x5beee67f` | `0x8c` |
| `gameplay_activities` | `setting_enable_activity_spawned_waypoints` | DingoActivity.EnableActivitySpawnedWaypoints | `0xba39e50` | `0xe2c57a52` | `0x8a` |
| `gameplay_activities` | `setting_enable_quest_system_debug` | DingoActivity.EnableQuestSystemDebug | `0xba39aa8` | `0xd64c3afe` | `0x7f` |
| `gameplay_activities` | `setting_force_use_mock_quest` | DingoActivity.ForceUseMockQuest | `0xba39b68` | `0xbf233e54` | `0x7d` |
| `gameplay_activities` | `setting_show_local_quests` | DingoActivity.ShowLocalQuests | `0xba39bf8` | `0xac8e489c` | `0x75` |
| `gameplay_activities` | `setting_auto_claim_quests` | DingoActivity.AutoClaimQuests | `0xba39c40` | `0x7fe60124` | `0x7e` |
| `gameplay_activities` | `setting_disable_quest_order_filtering` | DingoActivity.DisableQuestOrderFiltering | `0xba39ca0` | `0x007642a1` | `0x6f` |
| `gameplay_activities` | `setting_dev_workflows_enabled` | DingoActivity.DevWorkflowsEnabled | `0xba39e08` | `0x63dde121` | `0x7c` |
| `gameplay_progression` | `setting_enable_player_progression` | PlayerProgressionSystem.EnablePlayerProgression | `0xba1ca38` | `0xd7454aeb` | `0x28` |
| `gameplay_progression` | `setting_enable_graphs` | PlayerProgressionSystem.EnableGraphs | `0xba1ca50` | `0xdd0aafd4` | `0x29` |
| `gameplay_progression` | `setting_enable_competitive_rank` | DingoProgression.EnableCompetitiveRank | `0xba3a118` | `0x36fe569b` | `0x21` |
| `gameplay_dev_menus` | `setting_enable_dev_only_menu` | DelMarUI.EnableDevOnlyMenu | `0xba34198` | `0x65417461` | `0xa4` |
| `gameplay_dev_menus` | `setting_enable_content_browser_ui` | DelMarUI.EnableContentBrowserUI | `0xba341b0` | `0x8558f36c` | `0x9e` |
| `gameplay_dev_menus` | `setting_enable_legacy_progression_menu` | DelMarUI.EnableLegacyProgressionMenu | `0xba341c8` | `0x9a5c8c69` | `0xb3` |
| `gameplay_dev_menus` | `setting_enable_new_map` | DelMarUI.EnableNewMap | `0xba34390` | `0xd4f78d23` | `0xae` |
| `gameplay_dev_menus` | `setting_enable_old_buildkit_object_browser` | DelMarUI.EnableOldBuildkitObjectBrowser | `0xba344b0` | `0xc7e18264` | `0x9a` |
| `party_collision` | `setting_player_vs_player_collision` | DingoAdvance.PlayerVsPlayerCollisionEnabled | `0xba3a480` | `0x1638d4cf` | `0x24` |

Confidence `probable`. Effect of each switch not checked on console (ReSkate itself makes no claim beyond the write).
