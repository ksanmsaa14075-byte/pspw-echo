# Pause menu top-bar tabs (Store removal) — probe stage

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
