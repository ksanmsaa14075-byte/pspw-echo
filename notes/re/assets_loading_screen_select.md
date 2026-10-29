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

## Candidates in the 1.29 eboot

| IDA ea | `addr.h` | Role | Proof |
|---|---|---|---|
| `0x7e28f80` | `0x7a28f80` | find row | rows `[[this+0x40]+0x20]` stride 48, count `& 0x7fffffff`, name at `row+24` vs `this+0x58`, `this+0x60`, flag bytes `row+19..22`: same shape as PC `0x43d3dd0` |
| `0x7e288e0` | `0x7a288e0` | screen update (calls `select` as `vtable+0x68`, `boot` = `this+0x9a`, then reads `strlen(info+0x20)` = `BundleName`) | neighbour of the above, vcall result used as the info |

Not found yet: `select` itself (target of the `call [rax+0x68]` in `0x7e288e0`). No data pointer to `0x7e28f80` / `0x7e288e0` exists in
the eboot's data segments (scanned), so the vtable is not resolved. `0x7e28f80` could also be another config's row finder: unconfirmed.
Next: find the constructor storing this class's vtable, or hook the `[vtable+0x68]` call site's callee by tracing at run time.
