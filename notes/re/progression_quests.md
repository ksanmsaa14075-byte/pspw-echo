# Quest states: main missions (Update 1.29)

ReSkate: `Extension/Progression/mission_progression_override.cpp` (`quest_lookup_hook`, `component_query_hook`,
`hydrate_resolved_quest`, `apply_persisted_state`), `mission_progression_internal.h` (24 quest ids), addresses
`addr::mission_progression::*` (`Engine/Game/Build/20260929/mission_progression.h`). ReSkate only applies states already
saved (defaults or its Missions overlay); it never saves a completion by itself. User choice (2026-10-17): save them
automatically.

IDA base `tools/ida/eboot_129.i64`, offset = IDA ea - `0x400000`. Confidence `probable` (static only).

| Item | IDA ea | Offset | PC | Notes |
|---|---|---|---|---|
| `rs_flow_quest_lookup` | `0x2527ec0` | `0x2127ec0` | expression call site `0x83508c` + `quest_lookup` `0x825750` (inlined) | ready test `byte [manager+0x1d0]` = PC `cmp byte [rax+0x1d0],0` |
| `rs_quest_manager_offset` | `0xca67388` | `0xc667388` | — | `manager = ctx + u32 [this]` |
| `rs_quest_status_consumer` | `0x25183e0` | `0x21183e0` | `0x14082cab0` (status query call `0x82cbb9`) | reads `[component+0x18]`, tests `>0` / `==5` as PC `cmp eax,1` / `cmp eax,5` |
| `rs_query_context_construct` | `0x5127da0` | `0x4d27da0` | `query_context_constructor` | `(u64 ctx[3], handle)`; takes and drops its own reference |
| `rs_component_query` | `0x5128660` | `0x4d28660` | `component_query` `0x276c4f0` | `(ctx, descriptor, result[5], 0)` |
| `rs_quest_status_descriptor` | `0xca69110` | `0xc669110` | `quest_status_component_descriptor` `0x722b370` | passed by address |
| `rs_quest_status_type` | `0xca69060` | `0xc669060` | `quest_status_type` `0x722b210` | result[4] |
| `rs_query_result_vtable` | `0xbdacc68` | `0xb9acc68` | `query_result_vtable` `0x60de9c8` | result[0] |

Proof: in `rs_quest_status_consumer` the sequence after the map lookup is `call 0x5127da0(&ctx, handle)`, result
`{off_BDACC68, 0, 0, ctx[0], qword_CA69060}`, `call 0x5128660(&ctx, &qword_CA69110, &result, 0)`, then
`result[1] != 0`, `result[2] != 0`, `mov edx,[rcx+0x18]`, `test edx,edx; jle`, `cmp edx,5; jz` — the PC sequence at
`0x14082cbb9..0x14082cc05` with the same descriptor/type/vtable roles. Map (from `rs_flow_quest_lookup`): header
`manager+0x20`, root `manager+0x30`, node key `char*` at `+0x20`, handle at `+0x28`; `strcmp(key, id) < 0` goes to
`node[0]`, else candidate and `node[1]`; handle valid when its high dword is non-zero.
QuestState values (strings `QuestState_*`): 0 Invalid? / Created / Available / InProgress / Complete / Claimed (5).

Plugin (`local_quests=1`, client tick every 32 ticks): for each of the 24 ids, handle → status component; on a new
(handle, component) with saved 5 and state ≠ 5, writes 5 (as ReSkate's `apply_persisted_state`); state 4 or 5 not saved
yet → saves 5 (the server claim does not happen offline). Open: whether the mission graph reads the state before the
first tick after the entity exists (ReSkate applies it inside the lookup); whether Complete (4) is reached offline.
