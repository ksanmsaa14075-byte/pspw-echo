# UI Hub tiles: model registry natives (1.29)

- Reference: `Extension/UI/NativeMenu/native_hub.cpp` (`update_hub`), `native_menu_data.cpp` (`Context`),
  `addr::native_party::model_record` (PC `0x1915650`), `model_type` (PC `0x1917d70`).
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`).
- Also uses `rs_model_field`, `rs_model_create`, `model_value`, `rs_model_publish_value`, `ADDR_UI_MANAGER` / `ADDR_UI_MODEL`
  (`profile_player_card.md`, `progression_challenge_catalog_natives.md`).

## Result — confidence `probable`

| Name | IDA ea | `addr.h` | First 32 bytes |
|---|---|---|---|
| `rs_model_record` (`sub_1BE7430`) | `0x1be7430` | site `model_record` `0x17e7430` | `554889e541574156534883ec18488b1dece5650a4885f6488b03488945e00f84` |
| `model_type` | — | inlined | — |

## Evidence

1. PC `model_record` (`0x1915650`): `(manager, handle, u8)`, store `manager + 0x48` (or `+0x6d8` when the flag is 1), lock at
   `+0xf20`/`+0xf38`, records at store `+0x50/+0x58` (40 bytes), id map at `+0x588`/`+0xc18`.
   PS4 `sub_1BE7430(a1, a2, a3)`: `v3 = a1 + 72` (`a1 + 1752` when `a3 == 1`), lock `a1 + 3872`/`+3896`, id map `v3 + 1344`,
   records `v3 + 80/+88` divided by 40 (`* -858993459 >> 3`), record type `u16 +24`, parent `u32 +28` (`-1` = root), index
   `+32`, type table `v3 + 1464` (= manager `+0x600`), 72-byte entries. Same layout as PC.
2. PC `model_type` (`0x1917d70`): `u16 [record+4] & 0x7fff`, table `[manager+0x600]` (`+0xc90` when flag 1), entry `* 72`,
   `begin = [entry+8]`, `end = [entry+16]`, type = `begin != end ? [begin] : 0`. On PS4 it is inlined in `rs_model_field`
   (`0x1be7a70`): `v24 = sub_1BE7430(a1, v7, flag)`, `*(u16 *)(v24 + 4) & 0x7FFF`, `*(v28 + 1464) + 72 * idx + 8 / +16`
   with `v28 = a1 + 72`. Ported as C (`type_of` in `hub.c`).
3. Model registry (`Context::roots`): manager `+0x98/+0xa0` (= `0x48 + 0x50/0x58`), type table `+0x600/+0x608`: the offsets
   above. TypeInfoData field count `u16 +0x2a`, fields `+0x60` (24-byte entries `{u32 hash, u16 offset @8, type @16}`):
   checked in `sub_7829130` (`*(u16 *)(v3 + 42)`, `*(v3 + 96)`), same as PC.
4. The Hub schema hashes (`0x74b1ea1d` TileList, `0x3d13ff54` button style, `0xf0b42cc6` partition) are not in the eboot:
   they come from the UI data loaded at run time. Checked only at run time: schema size (392, 120), empty fill asset name
   `UI/Foundations/Styles/FIll/Common/FillStyle_Empty`; any difference logs `hub tiles: …` and changes nothing more.

`validé console` (user report, 2026-10-21).
