# profile player card: local UIPlayerInfo (1.29)

- Reference: `Extension/Customization/local_player_card_runtime.cpp` (`local_player_info_hook`, `publish_player_card`),
  `addr::profile::card_local_info_contract` (PC `0x7916d0`), `card_model_field_contract` (`0x1917db0`),
  `addr::engine::player_info_type` (`0x72591d8`), `string_type` (`0x765dcc0`), `ui_manager` (`0x71f5ef0`, model `+0x140`).
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`). Field arrays and type pointers inside
  TypeInfoData hold module offsets (add `0x400000` for IDA).

## Result — confidence `probable`

| Name | IDA ea | `addr.h` | Evidence |
|---|---|---|---|
| `rs_player_info_local` (`sub_2279490`) | `0x2279490` | site `player_info_local` `0x1e79490` | first 32 bytes `554889e54156534883ec204c8b358ec5fc094889fb498b06488945e8c745dc89` |
| `rs_model_field` | `0x1be7a70` | site `model_field` `0x17e7a70` | `554889e54157415641554154534883ec48488b05a8df650a894dbc8955b8488d` |
| `rs_ui_manager` | `0xca2e2d0` | `ADDR_UI_MANAGER 0xc62e2d0`, model `+0x138` | |
| `rs_player_info_type` | `0xca99ff8` | `ADDR_PLAYER_INFO_TYPE 0xc699ff8` | data `0xc5cdfd0`: hash `0x5c53e5e2`, size `0x108` |
| `rs_string_type` | `0xccb68b8` | `ADDR_STRING_TYPE 0xc8b68b8` | |
| padding | `0x23f3aa1` | `ADDR_PLAYER_INFO_CAVE 0x1ff3aa1` | `c3` then 15 × `90` (after the `get_local_info` wrapper) |

## Evidence

1. PC `card_local_info` (`0x7916d0`) is `mov rcx,[ui_manager]; test; jne 0x1406da310; xor eax,eax; ret`. `0x1406da310`:
   lookup `0xbf0f9789`, local player, id at `+0x100`, `call 0x1419193b0` = `model_find([rcx+0x140], &player_info_type, id,
   0xa941e23f, 0)`.
2. PS4: the same wrapper exists at `0x23f3ab0` (`mov rdi, cs:rs_ui_manager; test; jnz sub_2279490; xor eax,eax; ret`), but the
   two expression natives `sub_2FEB9D0` / `sub_2FEBA00` inline it. `sub_2279490(ui_manager)`: lookup `0xbf0f9789`
   (`-1089497207`), player list `+1224/+1232`, first player with `+64 == 0`, id at a run-time offset `+248`, then
   `rs_model_find(*(ui + 312), &rs_player_info_type, id, 0xA941E23F, 0)`. It is the PC callee.
3. Callers of `sub_2279490` (all code xrefs; no data pointer to it, module or IDA form): `0x21af105`, `0x21c687d`,
   `0x21c8337` (call), `0x23f3aba` (jnz, the wrapper), `0x2feb9e5`, `0x2feba15` (call). It cannot take an inline Detour:
   `mov r14, cs:__stack_chk_guard` (RIP-relative) at `+0xb`. The calls are retargeted to the padding, which holds
   `jmp qword [rip+0]` to the hook.
4. UIPlayerInfo field array (TypeInfoData `+0x60`, `0xbe36270`): field 0 `+0xa0` (own handle), 1 `+0x00` nested type
   `0xca9a060`, 3/25/26 `+0xd0/+0xc4/+0xd4` uint32 (cosmetics), 10 `+0xf4` (player network), 11/12 `+0xfc/+0xff` bool,
   17 `+0x105` bool (IsLocal). The same offsets ReSkate writes on PC: same layout.
5. Nested profile type `0xca9a060` (data `0xc5cddc0`, hash `0xaa1a8b5f`, size `0x60`, fields at `0xbe36030`): field 0
   `+0x28` CString, 2 `+0x4c` uint32, 3 `+0x40` persona type, 4 `+0x38` CString. ReSkate publishes DisplayName/PersonaName
   as fields 0 and 4 with `string_type`.
6. `sub_2275D90` (the game filling a UIPlayerInfo) publishes field 1 with `&qword_CA9A060` and fields 3/25/26 with
   `qword_CCB68D8` (uint32), confirming the field indices.

Not validated on console.

## RIP Card recipe (save and restore) — `validé console` (2026-10-19)

Run of 2026-10-18: the `player_card` table stayed empty (only the name was ported). ReSkate reads, saves and restores the
card template's recipe (`local_player_card_runtime.cpp`). Template key `0x814EB67A` (2169419386).

| Role | PC | PS4 IDA | `addr.h` | Evidence |
|---|---|---|---|---|
| appearance manager global | `engine::appearance_manager` `0x71eaba0` | `0xca23518` `rs_customization_loadout_manager` | `ADDR_APPEARANCE_MANAGER` `0xc623518` | set in `sub_274A6A0` after `sub_1F40440(alloc 0x130)`; 113 xrefs; the card setter's callers and `sub_1F70BE0` use its `+0xf0` model and `+0x108/+0x110` map. |
| manager vtable | `0x6084c28` | `0xbd78dc0` | `ADDR_APPEARANCE_MANAGER_VTABLE` `0xb978dc0` | written first by the constructor `0x1f40440`, which also clears `byte [+0x18]` (PC `card_recipe_ready` = `movzx eax, byte [rcx+0x18]`). |
| `card_recipe_set(manager, template, mode, native)` | `0x51f1b0` | `0x1f42230` `rs_card_recipe_set` | site `card_recipe_set` `0x1b42230` | as PC: model lock `[+0xf0]` vtable `+0x60`/`+0x68` (PC `+0x58`/`+0x60`), template node in the map at `+0x108` (count `+0x110`, key u32 at node `+0`, next `+0x4c0`), mode `n` at node `+8 + (n-1)*0xb0`, publishes `native+8` to handle `[mode+0]` and `native+0` to `[mode+8]`; mode 1 does the same into mode 2 (node `+0xb8`/`+0xc0`). First 32 bytes `554889e5 41574156 41554154 534883ec 184889fb 488bbff0 00000048 894dd041`. |
| uint32 TypeInfo | `engine::uint32_type` | `0xccb68d8` | `ADDR_UINT32_TYPE` `0xc8b68d8` | the type `sub_2275D90` publishes UIPlayerInfo fields 3/25/26 with (TypeInfoData `0xccb5b78`, filled at run time). |

PC `card_recipe_get` (`0x517250`) has no PS4 counterpart found (likely inlined): the plugin reads the arrays the
model keeps for `[mode+0]` (items, 0x18 bytes each: asset, parameters, hash, slot) and `[mode+8]` (scalars) with
`rs_model_value`, as `sub_1F46E50` does for `[mode+0x90]`. The getter (`sub_1F46E50`, `sub_1F400C0`) and the mode-copy
`sub_1F43890` confirm the node layout (6 modes of 0xb0).

Plugin (`local_player_card`, `update_card_recipe`): client tick, once the manager is ready; restores the saved card
once (setter, mode 1), then saves it when it changes (stored with the loadouts as `:player_card`, written to the
`player_card` table in ReSkate's format), and publishes fields 3/25/26 of our UIPlayerInfo.

Console test 2026-10-19 (user confirmed the card is kept): session 1 `player card: changed (37 words), saved` (4×),
row `own_pcard_icon_dev_00000` / `own_pcard_title_gen_00057` / `own_pcard_bg_gen_00002`; session 2
`save db: 2 loadout(s) loaded (RIP Card included)` then `player card: saved card restored`.
