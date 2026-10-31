# Pause menu top-bar tabs (Store removal)

- Reference: `Extension/UI/NativeMenu/native_menu.cpp` (`insert`, `trim_store`, `find_tab`), `native_menu_internal.h`
  (`content`, `items`, `tab_data`, `label`).
- Confidence: `à vérifier`. No address involved: the stack is read through the model API already used by `hub.c`.

## Status

Only a read-only probe exists (`pause_tabs_probe`, `hub.c` `log_pause_tabs`). It logs once:
`pause tabs: n=… selected=… | [i]LABEL key=XXXXXXXX …`. Nothing is written to the menu.

Constants taken from the PC source, checked at run time only (size gates, soft fail): core hash `0xde615b97` / size 1392,
stack item stride 1424, `Content` `0x716496c8`, `Items` `0x61742cb4`, tab data `0x0791c4f7`, label `0x58c9d354`,
selected index `0x18f8355b`, stack key `u32` at item `+0x568`.

## Why the probe first

- PC removes the Store only together with its own tabs: the pause menu needs >= 5 stack items, and the stack shows the
  new tab's page only if its length changes (PC keeps a Store copy last ~50 ms, then drops it).
- An earlier attempt on this project (Store erased without replacements) crashed after ~134 s and, in a later build, did
  not find the Store at all (console 2026-10-20). Which labels/keys the 1.29 stack really holds is unknown.

## Next

Console: open the pause menu, paste the `pause tabs:` line. Then decide the removal (index of Store, whether `n - 1 >= 5`
holds, selection handling) from that line.

## Console 2026-10-22 (probe)

`pause tabs: n=5 selected=1 | [0]Map key=80001a7e [1]ID_MENU_HUB key=80001a7f [2](empty) key=80001a82 [3]ID_MENU_STORE key=80001a86 [4]ID_MENU_SOCIAL key=80001a8d`

Store is at index 3, Social last. Removing Store alone leaves 4 items (< 5): one replacement is needed.

## Implementation (`hide_shop_tab`, default 1) — `probable`, nothing tested

`replace_store` in `hub.c`, as ReSkate `insert` offline (only Mod Options): Store item taken out, a copy of Social's item
with key `0x52534d50` appended last (stack stays at 5), label "MOD OPTIONS", Hub's icons (`0xd4f0f044`, `0xbc92d1fa`, `0xa3c18619`).
If `selected >= store index`, a Store copy is left last for >= 50 ms (length change, `trim_store`), then dropped.
Known limit: the page is Social's (no owned `Page_Widget` yet).

## Three tabs (2026-10-28) — `probable`, nothing tested

`replace_store` now appends ReSkate's three tabs after removing the Store: Multiplayer (key `0x52534d50`, Social art from the
texture registry), Mod Options (`+0x100`, Skatepedia SkateTricks), Mod Manager (`+0x200`, the Store's own icon fields read
before it leaves the stack). The stack goes 5 -> 7 items, so its length changes by itself and the Store copy of the earlier
build is gone. Each page is still Social's (`ui_texture_registry.md` for the art).

## Own pages (2026-10-28) — `validé console` (screenshots)

Each tab's page is a fresh `Page_Widget` model (`0x5844be65`, 1968 B), as ReSkate builds it (`native_menu.cpp`): created with
`g_create`, started from the created model's own bytes (an all-zero publish crashed the game, signal 11), then only Social's
fields are copied over: Ref `0x22705a14`, Back action `0x10810f0b`, title `0x3781b603`, body stack `0x716496c8`, flags
`0xe1d821a3`/`0x616cb924`. Tab navigation (`0xfafda1a6`) and Social's footer (`0x02a54e13`: `AnchoredContentPresenter` with
`Label_Widget` `ID_CROSSPLAY_ENABLED`) are not copied, so the footer prompts of Social are gone and only "Retour" stays.
- Body: `HorizontalPartition_LinearFocus` -> `VerticalPartition_GroupFocus` -> `Label_Widget`, three data models cloned from
  Social's first sub-tab (`native_body`), text with the plain-text flag `0x042924a4`; `\n` breaks lines. Shows the state of
  RS_CONFIG options (read-only).
- Native buttons are blocked: no `LabelButton_Widget` in any resident page tree and `find_asset(domain, name)` (PC
  `0x41b5800`, hash `h = (h*33) ^ lower(c)` seed 5381, owners `domain_owners` +0x48) is not found in 1.29 by byte patterns.
- ReSkate's own pages (server browser, MAPS/WORLD/... tabs) are drawn by its overlay over this native frame, with a
  translucent black backdrop (`Background_Widget`, style `BackgroundStyle.Black.Opaque`, opacity 0.75).
- Backdrop probe (log of 2026-10-29, `backdrop_probe=1`): one `Background_Widget` presenter is resident under registry root
  `d80a7da6`. Data `4d7e89f7` (32 B): `ff242844` int = 11, `ccf9c3c6` Ref -> style `9f5f4db5` (64 B: `87638719` bool Opaque = 1,
  `22092eae` float opacity = 1.0, two 48 B structures), `302ee3e8` pointer = 0. Same schemas and values as ReSkate's
  `native_menu.cpp`, so `hub.c page_backdrop` builds ReSkate's backdrop from it: the blueprint and the style bytes are taken once
  (`find_backdrops`, root `d80a7da6` only), the style is copied with Opaque off and opacity 0.75, and the item goes in the page's
  `2d393a3a` stack. The overlay then writes only its drawn pixels (`overlay_page_native_backdrop`).
  The resident style is a white one (fill at +16 = 1.0 1.0 1.0 0.0): the copy sets that RGB to 0. Its object pointers
  (`30d3e3de`, `5d9123cf`) are copied only when `rs_object_release` never releases them (weak bit 2, or static `[obj+0x15] & 0x20`);
  its text `187bbd85` keeps the new model's. The stack item and the data are new models (nothing copied from Social: copied counted
  references crashed the travel, as `native_body`). Confidence: validé console (2026-10-29: black translucent full-screen veil,
  travel to SUMR Camp without crash).

## Other menus share the menu core schema (console 2026-10-31, validé console)

`for_roots(MENU_CORE, …)` visits every root of schema `0xde615b97`, not only the pause menu. The replay editor's menu is one:
clearing its field `0x75320e5f` (the pause menu's top bar wallets) every 0.5 s left its Advanced Edit Keyframe and Effects
settings empty. Found by bisect (`local_hub`, `hide_shop_tab`, `own_pages`, `hub_pages`). `watch_tabs` now only touches the
core whose stack holds our key `RSMP`.
