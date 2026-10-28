# UI texture registry (tab icons of the pause menu, 1.29)

- Reference: `Extension/UI/NativeMenu/native_menu_data.cpp` (`with_texture_assets`, `publish_tab_icons`), PC
  `addr::native_menu::texture_registry` (`0x775dfe8`), initializer PC `0x4313cb0`, lookup PC `0x4313bc0`.
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`).
- Confidence: `validé console` (2026-10-28): the registry holds `UI/Textures/...` image assets (vtable `base+0xbcf8f88`), the four ReSkate tab icons are found once the pause menu has loaded them, and the Skatepedia SkateTricks icons written to the Mod Options tab show in the pause menu.

## Candidate

| Name | IDA ea | `addr.h` |
|---|---|---|
| registry global `qword_CDB8BB8` | `0xcdb8bb8` | `ADDR_TEXTURE_REGISTRY` `0xc9b8bb8` |
| initializer `sub_7EF8550` | `0x7ef8550` | — |

## Evidence (shape only)

1. `sub_7EF8550` = PC `0x4313cb0`: allocates 0x10 bytes holding two type pointers (`0xc9c9950`, `0xc9ca730`, copied from
   `off_C0DD288`; PC: image `0x7767800`, texture `0x7768538`), registers them, then allocates the registry and stores it in a
   global. The size is 0x1a0 here and 0x1b0 on PC (a field fewer).
2. Layout read by `sub_7EF8E20` / `sub_7EF8B90` (users of the global): mutex at `+392` (= `0x188`), bucket table `+152`
   (= `0x98`), bucket count `+160` (= `0xa0`, u32), node `{key u64, value, next @ +16}`, as the PC lookup `0x4313bc0`. A second
   map at `+200` holds vectors of 24-byte entries.
3. Against: nothing names the two types, and asset names are not in the eboot (loaded at run time). Not proven that this
   registry holds the image assets.

## Probe

`texture_probe` (default on), `hub.c` `probe_textures`, once: `textures: registry=… buckets=… nodes=… | social yes/yes, tricks
yes/yes, vtable(base+)=…` and 3 `textures sample:` lines. A `yes` proves the registry and gives the image asset vtable
(offset from the module base) for the static type check.

## Next

Console: paste the `textures:` and `textures sample:` lines. If the four names are found, the icons go in with
`publish_tab_icons` (fields `0xd4f0f044` Icon, `0xbc92d1fa` FocusIcon).
