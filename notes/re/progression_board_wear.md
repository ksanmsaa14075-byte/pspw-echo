# Board wear (1.29) — confidence `probable`

- Reference: `Extension/Progression/board_wear.cpp` (`install_board_wear_hold`, `set_fields_hook`),
  `addr::script_natives::set_fields_entry` (PC `0x71a1640`), `set_fields` (PC `0x4681170`); `BoardWearEnabled` in
  `Extension/Settings/gameplay_settings_internal.h` (DingoAdvanceSettings, hash `0x6397e070`, offset `0x21`), applied
  from `Runtime/client_tick.cpp` `enable_saved_feature("BoardWearEnabled", …)` (a saved ReSkate preference, off by default
  on PC; on by default here, since the live game accumulates wear).
- Plugin: `src/features/progression/board_wear.c` (`board_wear=1`), the setting in `src/features/boot/engine_settings.c`.
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`).

## SetFields native

| Item | IDA ea | `addr.h` | Evidence |
|---|---|---|---|
| native row `{u32 0xbdc6524d, fn}` | `0xc125c98` (SCE_RELRO, read-only) | site `set_fields_row` `0xbd25c98`, slot `ADDR_SET_FIELDS_SLOT` `0xbd25ca0` | the only occurrence of the u32 `0xbdc6524d` in the whole image; `+8` = `0x814bf00` (module offset) |
| `rs_native_set_fields` | `0x854bf00` | `ADDR_SET_FIELDS_FN`, site `set_fields` `0x814bf00` | `554889e5 41574156 41554154 534883ec 38488b1d 189bcf03 488d75c8 4989d748` |

Decompiled `rs_native_set_fields(a1, a2, int64 *args)`: entity from `args[0]`, `args[1]`/`args[2]` u32 passed to the
final dirty call, `args[3]` → u32 base offset, `args[4]` → u8 field count, `args[5]` = u32 offset array, `args[6]` =
field type array, `args[7 + i]` = value pointer of field `i`; each field is copied to `component + offset[i] - base`
(`sub_5158050(type, args[i+7], v5 + offset - base, …)`). Same argument layout as the PC reads in ReSkate
(`argv+3*8`, `+4*8`, `+5*8`, `+7*8`).

The row is in SCE_RELRO: written through `apply_patch` (expected value = the relocated function pointer, checked first;
page made RW for the write, then restored).

## BoardWearEnabled

Field record found by its hash in the data: `0xbe3a468` (`addr.h` site `setting_board_wear_enabled` `0xba3a468`):
`{0x6397e070, 0x21, bool}`: same offset as PC. It is record 5 of the TypeInfoData `0xc5d3038` (size `0x30`, 10 fields),
installed in `rs_DingoAdvanceSettings_type` `0xca9ef08` (`ADDR_ADVANCE_SETTINGS_TYPE` `0xc69ef08`) by the static
initializer `0x301dac0` (class name string `"DingoAdvanceSettings"` at `0x301dba4`). The game looks it up through the
registry with the lookup inlined (`0x226ff0d`: `lea rcx, TypeInfo; div [registry+0xd0]; [registry+0xc8]`).
Same class, record 8: `FastTravelPointsEnabled` `{0x44aaefd6, 0x29}` (`0xba3a4b0`). `DingoProgressionSettings`
(`0xca9c188` / `0xc69c188`, data `0xc5d2e48`, size `0x28`, initializer `0x301d0fa`), record 0:
`EnableNeighborhoodRank` `{0x0567af2b, 0x20}` (`0xba3a100`).

## Open points

- The two graph keys (`0x73271441`, `0x81d6d4c8`) come from PC data: not checked on PS4 (game data, not in the eboot).
  A zero write of the same shape from another graph is forwarded and logged (4 times) with its key, to confirm on test.
- Not validated on console.
