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
