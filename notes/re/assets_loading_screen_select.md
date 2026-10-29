# Loading screen selection (1.29) — work in progress

- Reference: `Extension/World/loading_screen.cpp` (hook of `select(screen, boot)`), `Engine/Game/UI/loading_screen_selection.h`,
  `Engine/Game/Build/20260929/level_loading.h` (`loading_screen_select_contract`, RVA `0x43d3d00`) and `loading_screen.h` (RimeLoadScreen
  vtable `0x65a75f0`, config type `0x7767300`, info type `0x77671e8`).
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea - `0x400000`).
- Confidence: `à vérifier` — nothing hooked, nothing called on the console.

## What PC does (read with objdump on `Skate.exe`)

`RimeLoadScreen` vtable (18 slots): slot 8 (`+0x40`) is `select(this, boot)`, slot 9 (`+0x48`) finds the override row:

- find row (`0x43d3dd0`): rows of `[[this+0x40]+0x20]`, stride `0x30`, count `[array-4] & 0x7fffffff`; the row's level name (`row+0x18`) is
  compared with the strings at `this+0x58` / `this+0x60`; platform and session-type flag bytes at `row+0x13..0x16`.
- select (`0x43d3d00`): `[this+0x40]` null -> 0; row = find row(); if row and (not boot or `row[0x28]`) -> `row[0x20] & ~4`; else
  `[this+0x40][(boot^1)*8 + 0x28] & ~4`.

## Result in the 1.29 eboot — `validé console` (loading screens of the five official maps and San Vansterdam at boot, tested 2026-10-29)

`RimeLoadScreen` vtable `0xc0d6718` (addr.h `0xbcd6718`), read at run time by `src/features/assets/load_screen_probe.c`:

| Slot | IDA ea | `addr.h` | Role |
|---|---|---|---|
| `+0x58` | `0x7e288e0` | `0x7a288e0` | update: `select(this, boot = this+0x9a)` through `vtable+0x68`, then `strlen(info+0x20)` (BundleName) |
| `+0x68` | `0x7e28f20` | `0x7a28f20` | `select`: same code as PC `0x43d3d00`; calls the row finder (`vtable+0x70`), `row+0x28` must be set at boot, returns `[row+0x20] & ~4` |
| `+0x70` | `0x7e28f80` | `0x7a28f80` | row finder, hooked (`load_screen_find_row` in `addr.h`) |

- Config (`this+0x40`): rows at `[config+0x20]`, stride `0x30`, level name `row+0x18`, info `row+0x20`, 15 condition bytes `row+8..0x16`
  (all 1 here), custom criteria `row+0` (empty); 5 rows (BAM, Isle of Grom, SDM_INT_001, SDM_INT_002, MPR), each with its
  `LoadScreen_*_Widget_bundle`. Default infos: `config+0x28` is 0, `config+0x30` is set.
- The finder returned 0 on every call (`[this+0x50]` is null), so the game fell back to the black default screen.
- The screen object's names (`this+0x58`, `+0x60`) still hold the level being LEFT when the finder runs (a travel showed the previous
  map's screen). The destination is the client description's `lm` (client_tick.c), stored by `load_screen_set_destination`.
- Hook: the finder looks the destination's row up by name (unconditional rows only, as ReSkate's `select` hook), else runs the game's
  own. At boot (`this+0x9a` set) it returns San Vansterdam's row and sets its `row+0x28` byte.
- Custom maps: nothing yet (objective 4); ReSkate builds an info by copying an existing one with the mod's bundle and widget GUID.
