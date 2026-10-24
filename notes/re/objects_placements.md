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

## Apply callback and server create (2026-10-19) — confidence `probable`

| Role | PC RVA | PS4 IDA | `addr.h` | Evidence |
|---|---|---|---|---|
| recipe apply callback | `0x718260` | `0x22ee010` `rs_placement_apply` | site `placement_apply` `0x1eee010` | the only function (≤ 0x800 bytes, IDA `0x1000000`–`0x3000000`) that copies recipe `+0`/`+4`/`+0x10`/`+0x40`/`+0x48`/byte `+8` into component `+0x30`/`+0x20`/`+0x10`/`+0x2c`/`+0x8`/byte `+0x3a` and the pose from recipe `+0x20`/`+0x30`, exactly as PC `0x718260` (whose byte `+0x3a` write is ReSkate's "BuildKitComponent +0x3a"). First 32 bytes `554889e5 41574156 41554154 534881ec d8000000 4c8b2505 7af50948 89fb488d`. |
| server create | `0x87df80` | `0x25e1cc0` `rs_placement_server_create` | — | called three times from the dispatcher's create branches with the manager (`rdi`), a recipe array (`rsi`: count at `-4` masked `0x7fffffff`, `0x50`-byte recipes, as PC), a byte, the player `[x+0xd08]` (`rcx`) and `r8 = 0`; calls `rs_placement_apply` (`0x25e2128`). |

**ABI difference:** PS4 `rs_placement_apply(recipe, …)` receives the recipe in `rdi` and the 24-byte entity reference **by value on the
stack** (`a7..a9` in the decompile); PC receives `(entity*, recipe*)`. The plugin hook is declared
`uint64_t (const uint32_t *recipe, EntityRef entity)` with `EntityRef` = 3 × `u64` (System V passes it in memory, first stack slot).
ReSkate's `PlacementApplied::entity` is the first `u64` of that reference; the plugin logs on the first 5 creates whether it is
found in the manager's id table (check on console).

Recipe words (same as PC `PlacementCreateRecipe`): `[0]` item hash (djb2 of the build-kit key), `[1]` variant, `[2]` park context
byte (127), `[4..5]` native owner, `[8..10]` position, `[11]` = 1.0, `[12..15]` rotation x,y,z,w, `[16]` mode (1 confirmed, 4 preview),
`[17]` source.

Player globals seen in the create branch: `[player+0xd08]` → server player; component = player − `dword_CC05048` (parent offset) +
`dword_C531A90` (component offset), native owner at component `+0x98` (ReSkate `player_parent_offset` / `player_component_offset`).
Not used yet (restore step).

Plugin step 2 (`local_placements=1`, `src/features/profile/placements.c`): saves only. The hooks copy the applied recipes (only on
the thread inside the message handler) and, after an explicit delete message, the table's entities; the client tick maps the level
to ReSkate's map key (`bam`, `grom`, `mpr`, `stadium_1`…), turns confirmed build-kit recipes into objects and writes the map's layout
to `/data/OrbiSkate/objects.sqlite3` (ReSkate's `placement_definitions` schema, kind `placements`). Restore not done.

## Restore (2026-10-19) — confidence `probable`, nothing `validé console`

- Server: constructor `sub_548010` writes vtables `off_BDB0098` (+0), `off_BDB0180` (+0x40), `off_BDB01B0` (+0x1a8), zeroes
  +0x1b0..+0x1c0 and stores itself in `qword_CA30928`; destructor `sub_25FBFE0` writes them back and clears it: PC
  `0x88baa0` / `0x88d1e0`, `engine::game_server` `0x71f8ad0`. Not used by the plugin (kept for reference).
- Park manager tick (PC `0x88a2e0`): `sub_25DEB00`, the only function testing manager bytes `+0x40`, `+0x41`, `+0x43`, `+0x42`
  in that order; one caller `sub_2744790`. Not hooked.
- Local player of the native create branch (PC `0x142eb5790`, inlined): `message+0x18` = connection; first entry of its
  `+0x6c8`..`+0x6d0` vector with `[entry+0xd68] == 0`, player = `[entry+0xd08]` (IDA `0x25e95b4`..`0x25ea07b`).
- Native owner: `[player − u32 [0xCC05048] + u32 [0xC531A90] + 0x98]` (`0x25ea099`, `0x25ea092`, `0x25eb3df`, read `0x25eb84d`).
- Server create arguments (PC create handler `0x87deeb`: `(manager, &recipes, byte msg+0x54, player, 0)`, PS4 `0x25ebc77`): the
  plugin passes `(manager, recipe words, 0, player, 0)`, the recipe being ReSkate's `PlacementCreateRecipe` (count 1 at words−4).

Plugin: the client tick sends one saved object at a time, 5 s after a new placement manager is seen, only when the placement
messages ran on the client tick's thread (otherwise it logs `restore … waits: placement messages run on another thread` and does
nothing: CLAUDE.md allows game calls from the client tick only). The applied recipe of a restored object is matched to its saved
entry by item and pose (ReSkate `claim_restore`), so it is not saved twice. To check on console: that thread condition, the
`created entity … found in the table` line, and a restored object visible where it was placed.

## Restore thread (2026-10-21, console log)
Log: `restore of 'bam' waits: placement messages run on another thread` (5 times, 12 saved objects, messages every few seconds): the placement
messages do not run on the client tick's thread on 1.29, so the restore never started. Fix: the tick prepares the recipe (`g_send_recipe`),
the placement message hook sends the server create right after the original handler returns, on the message thread (CLAUDE.md exception:
hook called by the game, thread that calls it, result awaited at once). To check on console: `restore create N sent on the message thread`,
`created entity … found in the table`, the objects visible after a restart.

### Run 2026-10-21 15:29 — console log — restore `validé console`
`restore of 'bam' object 1 … queued` (+34217 ms), `restore create 0 sent on the message thread` (+40011 ms), `objects 0 -> 1`,
`'bam' object 1 own_bkrails_generic_rainbowraillarge_00004 restored, entity 0x250000000501`; the user sees the object after the restart.
The queue waited about 6 s for the next placement message. The native owner read was 0 (`owner 0x0`) and the create worked anyway.
Only one object was in the save for that run.

## Placement tick and server delete (2026-10-24) — confidence `probable`, nothing `validé console`

The restore above only ever got one object back per level: `0x09b7ea47` comes once per level load (log 2026-10-21 and
`orbiskate_exrazer.log`: objects 2 and 3 `did not acknowledge`, no placement message for minutes). Placement messages only
run at load and on edits, so they cannot carry a stream of creates. ReSkate sends its creates from the park tick on the
server thread (`local_park_rotation.cpp` `park_tick_hook` → `update_placement_creates`); the PS4 equivalent used here is the
placement manager's own tick, called by the same server update.

| Role | PC | PS4 IDA | `addr.h` | Evidence |
|---|---|---|---|---|
| placement tick `(manager, float delta)` | (ReSkate hooks the park tick `0x88a2e0` instead) | `0x25e88e0` `rs_placement_tick` | site `placement_tick` `0x21e88e0` | only caller `sub_2744790` (server update; it also calls the park tick `sub_25DEB00` just after): `mov rdi, cs:qword_CA308E0; … call sub_25E88E0` (`0x2744880`..`0x274489e`), with the frame delta in `xmm0`. `qword_CA308E0` is written at `0x274a3bc` with the object `rs_placement_construct` just built (`0x274a3a0`): it is the placement manager. The tick reads the table count `+0x1c` (`*(a1+28)`) and calls `rs_placement_server_delete` (`0x25e91f1`). First 32 bytes `554889e5 41574156 41554154 534881ec f80d0000 4c8b2d35 d1c509c5 fa118524`; the 20 displaced bytes are push/`sub rsp,0xdf8`, no RIP use. |
| server delete `(manager, &ids, reason, notify, -)` | (ReSkate sends the client delete-list message, `send_placement_delete`) | `0x25e0ee0` `rs_placement_server_delete` | function `placement_server_delete` `0x21e0ee0` | called by the delete-list branch of `rs_placement_message` (`0x25ebdec`): `rsi` = an EASTL vector `{u32 *begin, u32 *end, …}` built from the message's id list at `message+0x48` (count at `-4`, as ReSkate's delete payload), `edx` = `message+0x40`, `ecx` = 0. In the function: returns at once if `manager+0xc` is 0; for each id, finds the `{u32 id, entity +8, next +0x18}` node in the `+0x10`/`+0x18` table, unlinks it and decrements `+0x1c`. `edx` is only used as an index into a 3-entry name table for its log (`dec; cmp 2; ja "Invalid"`, `0x25e185e`); `cl` picks "server"/"player" and, when set, sends a message `0x4DF8F115…` to the players (the message branch passes 0). The vector is only read (`[rsi]`, `[rsi+8]`, `0x25e0f5f`); the caller frees it. First 32 bytes `554889e5 41574156 41554154 534881ec 98020000 4c8b2d35 4bc60949 8b450048`. Also called by the tick (`0x25e91f1`, `edx`=`ecx`=0), `sub_25EC9A0` (owner/mode cleanup) and `rs_placement_server_create`. |

Plugin (`src/features/profile/placements.c`): the restore create is now sent from the tick hook, once a `0x09b7ea47` message
said this manager's level is ready (cleared again on `0x4963ab67` / `0x840d85e2`, the first load / unload messages of the
logs), one object per client maintenance tick. The plugin calls the delete as the message branch does:
`(manager, &{ids, ids + n}, 1, 0, 0)`. To check on console: `placements: tick hook on thread …`, every saved object
`restored`, and `session objects: deleted N object(s)` followed by the object gone from the world.
