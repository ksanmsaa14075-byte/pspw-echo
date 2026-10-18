# Object placements (1.29) — work in progress

- Reference: `Extension/Objects/local_placements_runtime.cpp` (message/apply/construct/destroy hooks, server create from
  the park tick `Extension/World/local_park_rotation.cpp` `park_tick_hook`), `placement_create_queue.h`
  (`PlacementCreateRecipe`), store `objects.sqlite3`.
- Depends on `local_cosmetics` and `local_objects` (objects can only be placed once the Object Browser works).

## Found so far (IDA 9.4, `eboot_129.i64`)

| Item | PS4 IDA ea | Evidence |
|---|---|---|
| placement message dispatcher | `sub_25E9290` (`554889e5 41574156 41554154 534881ec 78020000 488b0585 c7c50948 8b004889`) | the only function using every message type hash of ReSkate (`0x705a6a69` create, `0x2f51fbd9` copy, `0x9a1d7771`, `0xe6f66136`, `0x8898bdc0`, `0xd124eaf0`); type read at `message+12` as PC `placement_message_hook` (`message + 0xc`) |
| manager id table | — | `sub_25E0EE0` / `sub_25EC9A0` walk `manager+0x10` buckets, `+0x18` bucket count, `+0x1c` count, node `{u32 id, entity +8, next +0x18}`: ReSkate's `TableNode` |
| native owner | — | create branch reads `[player+0xd08] - dword_CC05048` then `[component + dword_C531A90 + 0x98]`: ReSkate's `player_component_offset` component `+0x98` |
| `sub_25EC9A0(manager, owner, mode, 0, 1)` | — | collects the ids of one owner's objects of one mode (4 preview, 1 confirmed), then `sub_25E0EE0(manager, &ids, …)` deletes them: not the create |

Still to find: the server create (inlined into the dispatcher's create branch), the recipe apply callback (PC
`0x140718260`), the manager construct/destroy (or a global), the park tick (server thread; PC `0x14088a2e0`), and a map
identity for the saved layouts.

## Manager, message handler, constructor (2026-10-18) — confidence `probable`

| Role | PC RVA | PS4 IDA | `addr.h` | Evidence |
|---|---|---|---|---|
| manager vtable | `0x60e0380` | `0xbdafb88` `rs_placement_manager_vtable` | `ADDR_PLACEMENT_MANAGER_VTABLE` `0xb9afb88` | PC vtable `[0]` = `0x886060` (message), `[2]` = `0x87ae20` (destroy). PS4 `[0]` = `sub_25E9290`, `[2]` = `sub_25E8000`. |
| message handler `(manager, message)` | `0x886060` | `0x25e9290` `rs_placement_message` | site `placement_message` `0x21e9290` | the dispatcher above; reads the type at `message+0xc` first, as ReSkate's hook. Only reached through the vtable (no direct call). First 32 bytes `554889e5 41574156 41554154 534881ec 78020000 488b0585 c7c50948 8b004889`. |
| constructor `(manager, allocator)` | `0x8792c0` | `0x25e7cd0` `rs_placement_construct` | — | writes the vtable, `+0x10` = empty EASTL buckets, `+0x18` = 1 bucket, `+0x30` = `rsi`. |
| destructor | `0x87ae20` | `0x25e8000` `rs_placement_destroy` | — | writes the vtable back then frees the table (`+0xb0/+0xbc`). |

Plugin step 1 (`log_placements=1`, `src/features/profile/placements.c`): read-only hook of the message handler, logs each
message type and the table count (`+0x1c`, after checking the vtable) before and after, first 200 messages. Purpose:
check on console that placing an object goes through this handler and changes the count, before any save/restore.

## Console test 2026-10-19 — handler and table `validé console`

Object Browser opened (`objects: category subscription answered, 16 categories, 120 tile(s)`), then:

```
placements: message 0x705a6a69, manager 0x10f22f9c90, objects 0 -> 1   create (ReSkate placement_adds_objects)
placements: message 0x705a6a69, manager 0x10f22f9c90, objects 1 -> 2   create
placements: message 0x9a1d7771, manager 0x10f22f9c90, objects 2 -> 1   delete (ReSkate: explicit object delete)
placements: message 0x5977ef0d, manager 0x10f22f9c90, objects 1 -> 1   not named in ReSkate (no count change)
```

So: every placement message reaches `rs_placement_message` with the manager first, the type at `message+0xc`, and the
id table count at `+0x1c` follows creates and deletes. Before that, 10 other types pass at level load, all with
0 objects (`0x4963ab67`, `0x167a0ad9`, `0xc2afbd15`, `0x3051e83c`, `0x52d00be9`, `0x09b7ea47`, `0x840d85e2`,
`0x0f61ad95`, `0xb56ea798`, `0xe0bfd57a`).

Next: the recipe apply callback (PC `0x718260`, gives the entity and the pose words) to save what is placed.
