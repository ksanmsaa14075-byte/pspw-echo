# multiplayer: the remote skater's skateboard (board entity, its source, its placement) — 1.29

- Reference: ReSkate `Extension/Multiplayer/Remote/native_skater_spawn.cpp` (`show_board`, `remove_board`, `CreationScope`),
  `native_skater.cpp` (`place_board`, `capture_local`), `native_pose_layout.h` (`read_native_board`), `native_creation_list.h`.
  PC `addr::`: `engine::board_entity_vtable` `0x6171808`, `engine::board_component_vtable` `0x6170e38`,
  `native_skater::board_from_component` `0x53f4e0`, `set_blueprint_transform` `0x2b69dd0`, `place_board` `0xf94c50`
  (+ `place_board_rig_call` -> `0x2e47d20`), `board_world_transform_event` `0xf97eb0`, `initialize_creation_list` `0x2e93f50`,
  `free_creation_page` `0x2715360`, `enable_board_resources` `0x2e4c430` (board holder slot `+0xf8`).
- Tool: IDA 9.4 MCP, `tools/ida/eboot_129.i64` (renames + comments, saved). Offset `addr.h` = IDA ea - `0x400000`.
  PC code read with `objdump` on the reference `Skate.exe`.
- Spawn and placement `validé console` (two consoles, 2026-10-24, user report): the board follows its skater. Seen: it wore the
  local player's deck design (fixed below, `à vérifier`), and the remote skater's feet go slightly through the deck.

## Result

| Name (IDA) | IDA ea | `addr.h` | PC counterpart | Confidence |
|---|---|---|---|---|
| `rs_skateboard_source_event` (`sub_1F28AB0`) | `0x1f28ab0` | — (model only) | ClientSkateboardSource spawn | `sûr` (read) |
| `rs_board_entity_vtable` (`off_BC55590`) | `0xbc55590` | `ADDR_MP_BOARD_ENTITY_VTABLE` `0xb855590` | `board_entity_vtable` | `probable` |
| `rs_board_component_vtable` (`off_BC54B50`) | `0xbc54b50` | `ADDR_MP_BOARD_COMPONENT_VTABLE` `0xb854b50` | `board_component_vtable` | `probable` |
| `rs_board_from_skater_entity` (`sub_1F946A0`) | `0x1f946a0` | `ADDR_MP_SKATER_ENTITY_COMPONENT` `0x618`, `ADDR_MP_SKATER_COMP_BOARD` `0x68` | `board_from_component` (`+0x628`, `+0x60`) | `sûr` (offsets) |
| `rs_board_entity_event` (`sub_BA4E30`, board entity vtable `+0x20`) | `0xba4e30` | — | `board_world_transform_event` | `probable` |
| `rs_blueprint_set_transform` (`sub_59480A0`) | `0x59480a0` | site `blueprint_set_transform` `0x55480a0` | `set_blueprint_transform` | `probable` |
| `rs_rig_set_world_transform` (`sub_11D68B0`) | `0x11d68b0` | site `rig_set_world_transform` `0xdd68b0` | `0x12e3150` (tail of `0x2e47d20`) | `probable` |
| `rs_board_entity_ctor` (`sub_BC2800`), `rs_board_component_factory` (`sub_BC4200`), `rs_board_placement_callback` (`sub_BA57D0`) | | — | | `probable` |
| board holder | entity `+0xe8` | `ADDR_MP_BOARD_HOLDER` `0xe8` | entity `+0xf0` | `probable` |

First bytes (32 in `addr.h`, only called through `checked_function`, never hooked):

- `rs_blueprint_set_transform`: `55 48 89 e5 41 56 53 80 bf a5 00 00 00 00 74 05` (`push rbp; ...; cmp byte [rdi+0xa5],0`, PC `cmp byte [rcx+0xa5],0`, then `[rdi+0x60]`, `cmp [rax+0x9c],2` as PC)
- `rs_rig_set_world_transform`: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec`

## Evidence

- `rs_skateboard_source_event` is one of the `rs_entity_create` callers (`multiplayer_entity_create.md`), next to `rs_skater_source_spawn`. On its
  spawn event (`0xdc31dde`) it: makes a bus; builds a descriptor whose `+0x158` points at a 0x28-byte zeroed **creation list** (same layout as PC);
  `rs_entity_create(result, desc, {[data+0x88]&~4 (blueprint), 0, 0, [bus+8], 0, 0})`; walks the list pages (60 entities per page, last page
  count at `+8`, page size `0x1f0`) and runs on every entity the init pair with EntityInitData `+0x28 = 0`, `+0x2c = 0x101` (PC
  `initialize_creation_list`: same word); in the root entity's collection sets byte `+0x7d = 1` of the component of type `dword_C82DE58`
  (PC: ReSkate writes `+0x7d = 1` "no board physics"); if `!(flags & 0x2000000)`: init pair (context dword, word 1) and
  `rs_entity_place_notify(E, m, 0, 1)`; customization component (type range `dword_CA24048`) and the appearance routine; `[E+0xe8]` vtable
  `+0x100` `(holder, 1)` (PC `enable_board_resources` = holder slot `+0xf8`); `E` vtable `+0x170` `(E, m)`; frees the pages through the
  run-time pointer `off_C5FA470(list, page, 0x1f0)`.
- Board component: `rs_board_component_factory` allocates `0x80` bytes, type `dword_C82DE58`, vtable `off_BC54B50` (next to the skater component
  vtable `0xbc54dc8`, as PC `0x6170e38` is next to `0x6170410`).
- Board entity: `rs_board_entity_ctor` writes `off_BC55590` and zeroes `+0xe8` (holder), `+0x100`, `+0x108`, `+0x10a`, the fields the source
  writes afterwards. `off_BC55590` is the vtable whose `+0x178` is its own copy of the set-transform (`0xba5a00`, `multiplayer_entity_transform.md`),
  its `+0x170` tail-calls `+0x178`, its `+0x20` is `rs_board_entity_event`.
- `rs_board_from_skater_entity`: `rax = [rbx+0x618]; rax = [rax+0x68]; rax = [rax+0x18]; rbx = [rax]; type word [vcall+0x38]` in range
  `dword_C82E130` = PC `board_from_component` (`[rcx+0x628]`, `[rax+0x60]`, `[rax+0x18]`, `[rax]`, same type check). So skater component `+0x68`
  is PC `+0x60` (the usual `+8`).
- `rs_board_entity_event` on `0xe790f446` / `0x87525469` (the two PC event hashes): `rs_blueprint_set_transform([[E+0x40]+0x18], m)`, then
  `E` vtable `+0x170 (E, m)`, then `sub_11D68B0([[[E+0xe8]+0xb8]+0xe8], m, 0)`: PC `board_world_transform_event` then `place_board`
  (`[vt+0x158]`, `[[E+0xf0]+0xb8]` -> `0x2e47d20`: `[rcx+0xe8]` -> `0x12e3150(rig, m, 0)`).

## How OrbiSkate makes it (`src/features/multiplayer/remote_board.c`)

- Capture: the `entity_create_core` probe hook remembers the blueprint (`params[0]`) of each board entity the game makes. The local board is found
  with the `rs_board_from_skater_entity` walk; its world matrix (collection of `[E+0x70]`, as the skater root) is sent with every pose.
- Spawn (client tick, once the remote skater exists and a board root arrived): the source's sequence above, with the remote skater's bus
  `[re+0x40]` as the descriptor parent (ReSkate `r.parent`), `params[3] = [parent+8]`, the creation list checked (every entity in the level's context,
  none of ours or the local ones, the root in it) before any init. Appearance = the skater's request (`pose_sync_request_appearance`).
- Placement: from the remote skater's animation hook, `rs_board_entity_event`'s three calls with the received matrix.
- Removal: before its skater, through the bus destroy of `pose_sync_destroy_entity`.

## Not ported / not verified

- The board's 16 bones: see `multiplayer_board_render_pose.md`.
- The pages of the creation list are not freed (no call through `off_C5FA470`).
- The byte `+0x5c` of the component of type `dword_C82DFA0` and `E+0x10e` / flag `[E+0x100]` written by the source from its data (meaning unknown).
- Board cosmetics (deck, trucks, wheels): the default appearance request (mode 1) follows the local player's loadout, so the remote board
  showed the local design (console, 2026-10-24). Now the board's recipe goes out like the outfit (`remote_cosmetics.c`, datagram `'K'`,
  ReSkate `board_recipe_key` 1583459055) and is copied onto the remote board's customization component. `à vérifier`.
- Feet slightly through the deck: probably the 16 board bones (deck flex, trucks) left to the native rig. Now sent and written in a
  `board_render_pose` hook (`multiplayer_board_render_pose.md`), `à vérifier`.

Confidence: `probable` (every step read from the game's own source and matched with PC); `à vérifier` that the local board is created
through `rs_entity_create_core` (log line `remote board: the game created a skateboard`).
