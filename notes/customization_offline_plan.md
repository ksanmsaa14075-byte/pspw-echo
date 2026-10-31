# Customization offline: item browser, item origins, worn items, developer board / hoodie

Study of 2026-10-31, static only (IDA 9.4 `tools/ida/eboot_129.i64`, PC `Skate.exe` objdump). Nothing here is
validated on console. ReSkate sources: `reference/ReSkate/Extension/Customization/`, overlay
`Extension/UI/Overlay/item_browser_overlay.cpp`, addresses `Engine/Game/Build/20260929/{native_cosmetics,engine,
skater_slot_override,local_cosmetic_catalog,local_customization}.h`.

## Status, feature by feature

| ReSkate feature | What it does | PS4 already has | Missing |
|---|---|---|---|
| `local_cosmetic_catalog` + `local_customization*` ("pick any cosmetic") | publishes an OwnableData catalog + inventory where every installed item is owned; saves presets locally | **done**: `src/features/profile/cosmetics.c` (`local_cosmetics=1`), `loadouts.c`, `starter_loadout.c`, `save_db_cosmetics.c`, `save_db_preset.c`, `save_db_loadouts.c` (`customization_cosmetic_catalog.md`, `profile_cosmetic_loadouts.md`) | console confirmation that every grid shows every item as owned (the catalog fiche is still `probable`) |
| `item_browser` | favorites, search, filters (All / Favorites / Mods / Game items) inside the game's own item grids: tile rows of `GridListViewModel` reordered/filtered in place, a check mark / star in the rarity icon slot | the UI-model toolkit of `src/features/profile/hub.c` (`field`, `path`, `array_count`, `element`, `set`, `schema_type`, `hide_in_place`, `title_key`, `for_roots`, `make_model`/`new_model`); `ADDR_UI_MANAGER` + `ADDR_UI_MODEL` (PC `ui_manager` + `0x140` is PS4 `+0x138`); `model_write` site; the ImGui overlay (`src/features/debug_ui/`, `src/features/overlay/`) | no native function: only the data hashes of `item_browser.cpp` (`GridListViewModel` `0x7422aa5b` size 440, `OwnedItems` `0x345b75b1`, tile row `0xcbe47f59`, `OwnableViewModel` `0x6e591955`, `UIOwnableDataRef` `0xbbe34156`, key/title/category `0x7199d8ed`/`0xec725743`/`0x3389e313`, rarity path/style/icon). They are game data, probably identical on PS4, but the sizes (440, 416) must be checked at runtime by `schema_type` like hub.c does. A pad combination for favorite / filter (no keyboard: search through the OrbiSkate menu with the `ime.c` OSK) |
| `item_origins` | which mod an item comes from (from the merge's `item_sources` file), shown on the item card | nothing: mods are phase 3 (`pc/modmerge/` would have to write the sources file) | the whole feature; no native function. **Out of scope until phase 3** |
| `worn_items` | lists what the skater wears / rides now (slot, key, title) for plugins | loadout manager `ADDR_LOADOUT_MANAGER`, selected slot (uint32 of the `+0x1b0` binding, `skater_slot_override.md` step 6: no native needed), recipe reading (`remote_cosmetics.c` `capture()`, `save_db_loadouts.c`), installed items + categories (`cosmetics.c` `refresh_items`) | nothing native. Only consumer on PC is the plugin API; on OrbiSkate it would be a read-only list in the ImGui menu. Board template `0x5e61aaef` and slot hashes (`0x66071628` deck, `0x755d5ee0` grip, `0x976f18c4` cutout, `0x0add98be` trucks, `0xc83bb94e` wheels) are data: check them against a PS4 recipe dump |
| `developer_hoodie` / `developer_board` (+ `board_material`) | animates the colour parameters of the material instances of what a listed player wears / rides (rainbow, three-stop cycles) | board entity vtable `ADDR_MP_BOARD_ENTITY_VTABLE`, skater entity, component walk (`remote_board.c`, `remote_cosmetics.c`) | natives located this study (below); the "listed player" identity (Steam roster + backend lists: content creator, homie, Centrix, staff, developer) does not exist on PS4 / in `backend/` |
| `preset_lookup_guard` | survive a cosmetic mod whose preset bundle is missing | — | mods only (phase 3). `rs_add_shader_preset` located; `named_lookup` not searched |

## Functions located (fiches in `notes/re/`)

| Fiche | PC `addr::` | PS4 IDA ea | Module offset | Confidence |
|---|---|---|---|---|
| `customization_publish_materials.md` | `native_cosmetics::publish_materials` `0x1331420` | `rs_publish_materials` `0x1219860` | `0xe19860` | `probable` |
| `customization_set_shader_parameter.md` | `native_cosmetics::set_shader_parameter` `0x1312d00` | `rs_set_shader_parameter` `0x123ce30` | `0xe3ce30` | `probable` |
| `customization_material_item.md` | `native_cosmetics::material_item` `0x1330480` | `rs_material_item` `0x1219f40` | `0xe19f40` | `probable` |
| `customization_color_rgb_type.md` | `native_cosmetics::color_rgb_type` `0x7780c50` | `rs_color_rgb_type` `0xcde1400` (bss) | `0xc9e1400` | `probable` |
| `customization_skater_appearance_vtable.md` | `engine::skater_appearance_vtable` `0x61c9ec0` | `rs_skater_appearance_vtable` `0xbccc9c8` | `0xb8cc9c8` | `probable` |
| `customization_add_shader_preset.md` | `native_cosmetics::add_shader_preset` `0x52cb70` | `rs_add_shader_preset` `0x1f5dcc0` | `0x1b5dcc0` | `sûr` (identity) |

Not needed / not searched: `recipe_copy` (inlined on PS4, already replicated by `remote_cosmetics.c`),
`named_lookup`, `script_preset_reference`, `referenced_preset` (inlined in `rs_add_shader_preset`), `script_userdata`,
`item_material`, `material_preset_name`, `material_preset`.

## Ordered porting steps (one feature per step)

Each step: one commit, CI build, deploy, user test. Nothing goes to `addr.h` before its fiche; nothing `à vérifier`
is patched.

1. **Confirm "every item owned" (no new code).** **Done 2026-10-31: all the free content is owned, as on ReSkate (paid content is out of scope, ReSkate does not unlock it either).** Test: open Apparel, Accessories, Board, Tattoos, Gestures,
   Appearance; every installed item is selectable, equipping then restarting the game keeps it. Log: the
   `local_cosmetics` publish lines. Validates `customization_cosmetic_catalog.md`.
2. **Worn items, read-only, in the ImGui menu** **Done, works on console (2026-10-31).** (`src/features/profile/worn_items.c` + a "Worn items" section in
   `menu.cpp`). Game thread only: read in `client_tick`, copy strings for the menu thread. Reuses
   `ADDR_LOADOUT_MANAGER`, the `+0x1b0` selected slot, `remote_cosmetics.c`'s recipe reader, `cosmetics.c` titles.
   Test: equip a hoodie and a deck, the menu lists Top = that hoodie, Deck = that deck; change preset slot, the list
   follows. Also logs the board template key and slot hashes once (confirms the data constants).
   *Written (SKATER > OUTFIT tab), not yet tested on console. The log line `worn_items: preset …, recipe slots | template
   0x…: …` lists each recipe's template key and slot hashes, to compare with `0x5e61aaef` and the five board slots.*
3. **Item browser: favorites + filter** (`src/features/profile/item_browser.c`, built on hub.c's helpers, which
   should move to a shared `ui_model.c` first rather than be copied). First commit = a probe that logs the focused
   grid's schema size, tile count and the focused item key (`schema_type(0x7422aa5b, 440)`). Test: the log names the
   item under the cursor in each tab. Second commit = reorder/filter rows (favorites first, "Favorites" filter),
   favorites saved in `/data/OrbiSkate/` (new `save_db_favorites.c`). Test: star 3 items, they come first and survive
   a restart; the filter hides the rest; equipping still works. Pad binding: a combination unused by the CAS screen
   (to check with the user, ReSkate uses the left stick click).
4. **Item browser: search** via the OrbiSkate menu + `ime.c` OSK, text pushed to the item_browser state. Test: type
   "vans", the grid keeps only Vans items; clearing restores the grid.
5. **Board colour override, local only** (`board_material` without the identity lists: a menu colour picker for the
   local board). Needs `rs_publish_materials`, `rs_color_rgb_type`, `rs_skater_appearance_vtable`; write only into
   existing `ColorRgb` nodes (+0x10) and set `material+0x2f6`, so `rs_set_shader_parameter` is not needed yet.
   First commit = probe: log the board's controllers (`+0x30` names must be the three `Skateboard_*_Slot`), the named
   materials found (`Deck_Mat`, `DeckTop_Mat`, `Truck_Mat`, `Wheel_mat` by the lowercase djb2-xor hash), and each
   parameter node's type hash. Test: names and `0x885eff59` nodes appear. Second commit = write. Test: the deck
   graphic colour changes on screen and goes back when cleared; changing deck in CAS does not crash.
6. **Skater item colour override, local only** (`developer_hoodie` minus identities: rainbow on the worn top).
   Same natives, controllers named `…/CAS/Common/Slots/CAS_*_Slot`. Test: the hoodie cycles colours, stops and
   restores; changing top while animated does not crash.
7. **Missing board colour keys** with `rs_set_shader_parameter` (ReSkate inserts `graphic_color`/`base_color` when the
   material lacks them, priority 0). Test: a deck whose material had no base colour key gets coloured.
8. (Phase 2, with ReSkateServer) **Developer / staff marks** for remote players: needs identity lists served by
   `backend/` and the mark styles sent in the session protocol; then `update_developer_*` on remote actors
   (`remote_cosmetics.c` already has them). Test: two consoles, the listed one is animated on the other.
9. (Phase 3) **Item origins + preset lookup guard**, after `pc/modmerge/` writes an item-sources file.

## Open questions

- PS4 item controller fields: array `+0x90/+0x98/+0xa0` of the appearance component and item `+0x30` (slot name),
  `+0x48`, `+0x1f8/+0x1fc` are PC values not yet seen in PS4 code (only `+0x1f0`, `+0x218`, `+0xb0 & 2`, `+0x90/+0x98`
  of the item, and the node layout are). Step 5's probe settles them.
- Material parameter map: `+0x274` count, node type `+0x20`, flags `+0x28` unproven on PS4.
- `rs_color_rgb_type` is in `.bss`: valid only after its static initializer; its index (`+8`) is `0xffff` until the
  type is registered.
- Are the UI data hashes / sizes of `item_browser.cpp` the same on PS4 1.29 (game data, but PC is a later patch)?
- Pad key for "favorite" on the CAS screen, and whether the overlay can draw the star over a tile on PS4.
- Who are "listed players" without Steam? (backend lists by OrbiSkate account?) Decide before step 8.
- PS4 `rs_add_shader_preset` already tests `*ref` before the preset call but uses `preset + 24` unchecked: guard design
  differs from ReSkate's (hook the binding itself).
- The `addEsVector` / `addMaterial` name strings are unreferenced on PS4: the Lua material bindings may be registered
  through hashes, so `rs_set_shader_parameter`'s link to `addEsVector` rests on the body match only.
