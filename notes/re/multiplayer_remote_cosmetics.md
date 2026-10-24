# multiplayer: remote skater outfit (customization component recipe) — 1.29

- Reference: ReSkate `Extension/Multiplayer/Remote/native_cosmetics.cpp` (`capture_cosmetics`, `apply_cosmetic_recipe`),
  `native_cosmetics_layout.h` (`CosmeticMemory`, `NativeCosmeticRecipe`), `native_skater_spawn.cpp` (`update_remote_cosmetics`).
  PC `addr::native_cosmetics::recipe_copy` `0x5230b0`, `cosmetic_component_vtable` `0x6084c88`.
- Tool: IDA 9.4 MCP, `tools/ida/eboot_129.i64`. Offset `addr.h` = IDA ea - `0x400000`.
- Skater outfit `validé console` (log 2026-10-24 20:55: `slot 1 outfit applied ... 45 of 45 slots from the peer`).
  Board recipe (same code, datagram `'K'`, added 2026-10-24): `à vérifier`.

## Result

| Name (IDA) | IDA ea | `addr.h` | Role | Confidence |
|---|---|---|---|---|
| `rs_recipe_body_assign` | `0x1f341e0` | site `recipe_body_assign` `0x1b341e0` (already there, `profile_cosmetic_loadouts.md`) | deep copy of a recipe body | `probable` |
| inlined PC `recipe_copy` in `sub_1F3A8F0` | `0x1f3b793` (comment) | — (not called: replicated with the site above) | the game's recipe copy onto a customization component | `sûr` (read) |
| `rs_customization_mode_update` (`sub_1F33700`) | `0x1f33700` | — (not called) | mode / explicit / loadout-model subscription | `probable` |

`rs_customization_mode_update` first 16 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` (not in `addr.h`, only read).

New field offsets in `addr.h` (`ADDR_CUST_*`, `ADDR_RECIPE_RES_SLOTS`): every one is the PC offset - 8, as already seen for the
spawn's appearance fields (`multiplayer_remote_spawn.md`).

| Field | PC | PS4 | Evidence |
|---|---|---|---|
| dirty bytes | `+0x10a`, `+0x10d` | `+0x102`, `+0x105` | inlined copy, `rs_skater_source_apply_appearance` |
| mode | `+0x134` | `+0x12c` | `rs_customization_mode_update`, `rs_skater_source_apply_appearance` |
| explicit recipe | `+0x13c` | `+0x134` | inlined copy writes 2; mode update reads it |
| recipe body | `+0x150` | `+0x148` | inlined copy: `rs_recipe_body_assign(c+0x148, src)`; items `+0x150` |
| recipe resource | `[[c+8]+0x90] & ~4` | same | inlined copy, mode update (`+0x38` key read there) |
| template slots | `res+0x28` | same | inlined copy: count at `[res+0x28]-4` compared with the items count |

## Evidence: the inlined copy (`sub_1F3A8F0`, decompiled, and the event handler at `0x1f36142`)

Component = first collection entry whose u16 type is in `dword_CA24048`'s range (the customization component, as the spawn):

```
v133 = [[c+8]+0x90];  [c+0x134] = 2;  [c+0x102] = 1;  [c+0x105] = 1;
rs_recipe_body_assign(c+0x148, src);
if (count([v133 & ~4 + 0x28]) != count([c+0x150])) sub_1F4BA50(c+0x150, count, 0);   // resize items to the template's slots
```

PC `recipe_copy` `0x1405230b0` (objdump): `rbx=[[rcx+8]+0x90]; [rcx+0x13c]=2; [rcx+0x10a]=1; [rcx+0x10d]=1; call copy(rcx+0x150);
cmp count([rbx+0x28]) with count([rcx+0x158]); resize` — same sequence, PS4 = PC - 8. Two inlined copies found by searching
`c7 87 34 01 00 00 02 00 00 00` (`0x1f36142`, `0x1f3b794`); no out-of-line PS4 function.

`rs_recipe_body_assign` → `sub_1F4B870` (items): `strlen(asset)` then CString assign, params copy, then the 8 bytes hash|slot.
The asset pointer must be non-null: OrbiSkate passes `""` for an empty slot.

## Evidence: mode (`rs_customization_mode_update`)

`[+0x105] = 0`; `mode = [+0x12c]`, `explicit = [+0x134]`; `[+0x130] = mode ? (explicit ? 1 : 2) : (explicit ? 1 : 0)`.
Effective 2 looks the template key (`[res+0x38]`) up in `rs_customization_loadout_manager` and takes loadout `mode` (1..6, stride
0xb0) as the model (`+0x168`): that is how a remote spawned with mode 1 (ReSkate `initialize_appearance`) wears the **local**
player's outfit. With an explicit recipe (`+0x134` non-zero) the component keeps its own recipe. OrbiSkate writes mode 0 as ReSkate
(`put(c + 0x134, 0)` on PC), so the explicit recipe stands even if the explicit word were cleared later.

## How OrbiSkate uses it (`src/features/multiplayer/remote_cosmetics.c`)

- Capture (every second, client tick): local customization component (`pose_sync_customization(local entity)`), only when its dirty bytes
  are 0. Scalars and items as they are; an item with a hash and no name is sent as is (ReSkate resolves the name in the catalog: not ported,
  both ends run the same 1.29 data).
- Apply (client tick, a second after the remote's spawn): same component class and same resource as the local one, peer template key/version
  = `[res+0x38]`, scalar count and item count = the local recipe's and the template's slot count. Each local slot takes the peer's item of the
  same slot (else empty with the local parameters; a different parameter count keeps the item with the local parameters, ReSkate
  `fit_slots`). Mask, word and flag: the remote component's own. Then mode 0, explicit 2, both dirty bytes, `rs_recipe_body_assign`.
  After: the items pointer must be the game's own copy with the same count.

## Not verified

- That the local component's `+0x148` body holds the local outfit while it follows its loadout model (ReSkate reads it the same way on PC).
- That a hash-only item copied with `""` as name is shown on the remote (the local component has such items, per ReSkate's comment).
- No catalog check (item not installed / wrong category): a peer with a mod adding items could send hashes this game lacks.
- Skateboard: not done, the remote spawn makes no board entity of its own.

Confidence: `probable` (sequence read in two inlined copies and matched to PC); `à vérifier` for the hash-only items and mode 0 on PS4.
