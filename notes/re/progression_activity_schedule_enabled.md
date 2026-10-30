# rs_activity_schedule_enabled (Update 1.29)

- Reference: none. ReSkate only writes `DingoActivitySettings.ForceAllActivitiesEnabled`
  (`gameplay_settings.h` `force_all_activities_enabled_member`, `Extension/Settings/gameplay_settings_internal.h`);
  this reader is not in its `addr::`.
- IDA ea `0x24d2380`, offset `0x20d2380`, renamed `rs_activity_schedule_enabled`. Confidence: `probable`.
- Type (Hex-Rays): `bool (_QWORD *sched, unsigned idx, int, int, __int64 *, __m256 *, int)`, size `0x19e6`.
  Callers: `sub_24D7800` and itself (`0x24d3135`).

## Proof

Hex-Rays: `idx` past `(sched[78] - sched[77]) >> 5` → false. The activity name is `sched[73][idx]` (a `char *`, compared with
`strcmp`). It goes on (`LABEL_34`) when the name is in the live set (TLS context, `dword_CA3E7D0 + 192/208` tree);
otherwise it reads `DingoActivitySettings` (`rs_DingoActivitySettings_type`) `+0x72` (114), which is
`ForceAllActivitiesEnabled` (field record `setting_force_all_activities_enabled`, offset `0x72`) and returns **false** if it
is 0. Nothing is written before that test.

Three other functions read `+0x72` (`sub_24AE020`, `sub_24D55A0`, `sub_24D96A0`); not hooked.

## Why

Console log 2026-10-30 (b7f8c2e, `gameplay_activities=1` hence ForceAll = 1): the game asks `challenge service has` for
`QualifierPrototype_02..05`, `Plot-014/008/002-Qualifier-01_Prototype`, `Plot-001-Session-01-MegaTest` (no catalog entry,
native answer 0) and selects `QualifierPrototype_02..05` at Skatepark Rolling Waves (bare "4m", "5m", "7m" markers) and
`Plot-014-Qualifier-01_Prototype` at Bonski Skatepark (`ID_CHALLENGE_TYPE_QUAL` prompt). Deduced: ForceAll enables these
prototypes along with the real challenges, which need it for their markers (report of 2026-10-23).

## Bytes

32 expected: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec c8 01 00 00 89 8d 64 fe ff ff 48 8b 0d 8f 36 d7`.

Detour: 20 bytes displaced (`push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x1c8`), no RIP operand.

## Plugin

`gameplay_activities`: a name containing `Prototype` or `Test` → false (the path ForceAll = 0 takes for an activity off
the live set), each such name logged once; anything else → the original.

## Console 2026-10-30 (6f42754): no prototype blocked

Hook installed (`gameplay_activities installed at 0x24d2380`), not a single `dev prototype` line, the markers and the
`ID_CHALLENGE_TYPE_QUAL` prompt still there (user screenshots). Either this function never sees those activities, or it
sees them under another name (prefab names are lower case; the filter was case-sensitive). Next build: case-insensitive
filter and every distinct name the hook gets logged once (`activity schedule '<name>': native|dev prototype, returned N`).

## Console 2026-10-30 (304999d): never called — not the gate, hook removed

Not one `activity schedule` line in the whole session (Rolling Waves and Bonski visited, prototypes still there). The
function is not on the path of these activities; the hook and the `activity_schedule_enabled` site are gone. Next lead:
`UseDevEnabledActivities` (+0x86) left at the game's 0 (`engine_settings.c`).

## Console 2026-10-30 (a538ac0): the group, not one switch

UseDevEnabledActivities at 0 changed nothing (`Plot-014-Qualifier-01_Prototype` still selected and started). The user then
turned the whole `gameplay_activities` group off from the menu (game's values back) and reloaded: the prototypes were gone,
the real challenges still there with their markers. `gameplay_activities` is now off by default, as in ReSkate.
