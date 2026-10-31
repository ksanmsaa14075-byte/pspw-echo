# Native profile options (DingoProfileSettingsManager, 1.29) — confidence `probable`

- Reference: `Extension/Settings/local_native_settings.cpp` (`native_setting_get`, `native_setting_set`),
  `addr::profile::native_setting_get_contract` (PC `0x5c4860`), `native_setting_set_contract` (PC `0x5cd470`),
  `addr::local_native_settings::profile_settings_manager` (PC `0x71eff00`); storage `Store::native_profile_option`
  (`player_settings('/settings/native_profile_options/<location>', key)`).
- Plugin: `src/features/profile/native_settings.c` (`local_native_settings=1`), table `save_db_native.c`.
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`); PC `Skate.exe` objdump.

## Functions and data

| Name (IDA) | IDA ea | `addr.h` | First bytes |
|---|---|---|---|
| `rs_native_setting_get` | `0x207b4d0` | site `native_setting_get` `0x1c7b4d0` | `554889e5 41574156 41554154 534883ec 38488b05 48a51c0a 4989fe48 89f74989` |
| `rs_native_setting_set` | `0x207b6d0` | site `native_setting_set` `0x1c7b6d0` | `554889e5 41574156 41554154 534883ec 48488b05 48a31c0a 48895598 4989ff48` |
| manager owner global | `0xca22418` | `ADDR_PROFILE_SETTINGS_OWNER` `0xc622418` | manager = `[owner + 0x8678]` (`ADDR_PROFILE_SETTINGS_MANAGER`) |
| `rs_profile_settings_manager_ctor` | `0x207f0a0` | — | 208-byte object; `+0`/`+8`/`+0x10` = fixed vector begin/end/capacity, inline storage `+0x28..+0x40` (3 groups) |
| bool / int32 / float TypeInfo | `0xccb6960` / `0xccb69a0` / `0xccb6980` | `ADDR_BOOL_TYPE` / `ADDR_INT32_TYPE` / `ADDR_FLOAT_TYPE` | CString is `ADDR_STRING_TYPE` `0xc8b68b8` (not saved yet) |

## Evidence

1. The only code reading `[reg+0x8678]` outside the owner's own init (`0x1f22450`, `0x1f23a40`, `0x1f24c80`, `0x1f25d20`)
   are 5 expression natives `0x23a8d30..0x23a95b0`. Each does `mgr = [[0xca22418]+0x8678]`, checks `[mgr] != [mgr+8]`, then
   `group = [mgr][asset->+0x38]` and calls `0x207b4d0(group, asset->+0x30)` (getter) or `0x207b6d0(group, key, type,
   &box)` then `test al, al` (setter). PC callers do exactly this: `0x1406a46a2` reads the setting asset key `+0x30`,
   location `+0x38`, `0x1405c4390(manager, location)` = `[manager][location]`, then `native_setting_get(group, key)`.
2. Getter and setter both copy the key into a small string, hash it with FNV-1a (`811C9DC5h`, `imul 1000193h`) and
   compare with `bcmp`: same algorithm as PC `native_setting_get` (`0x1405c4918`).
3. Box `{type, data}`: `0x2452d26` calls the getter then `mov rcx, [rax+8]; lea rdx, rs_int32_type; cmp [rax], rdx; mov
   eax, [rcx]`. `0xccb6980` is float: `sub_25CD2E0` publishes a `vmovss` value with it. `0xccb69a0` = int32
   (DingoSkaterLoadoutSettings Min/MaxSkaterLoadoutCount records, `skater_slot_override.md`). bool:
   `progression_challenge_catalog_natives.md`.
4. The manager constructor `0x207f0a0` is called from `0x1f24c80` (`a1[4303] = manager`, i.e. `+0x8678`).

## Behaviour

- Location 1 or 2 (cloud groups): the setter hook calls the game's setter, reads the accepted value back through the
  getter and saves it; the getter hook restores a saved value that differs, through the game's setter, then reads again.
- Not ported: ReSkate's `own_defaults` (`Accessibility_Party_Menu_Narration` off once) and the camera-height listener
  (part of the Skater API). CString options are skipped.
- Not validated on console.

## Getter and setter on a missing key (IDA 1.29, 2026-10-31)

- Getter `0x207b4d0`: when the FNV-1a bucket chain holds no node with the key, `r15` ends on the end sentinel and
  `0x207b694 add r12, 28h` / `0x207b6aa cmovz rax, r12` return `group + 0x28` (the group's own empty
  box); otherwise `node + 0x18`.
- Setter `0x207b6d0` returns 0 when the key is missing (`0x207b88b cmp r14, [r15+r13*8]`), when the node's type
  `[node+0x18]` is not the type passed (`0x207b895`), or when `sub_7821670` finds the value unchanged (`0x207b8e6`); 1 after
  `byte [node+0x28] = 1` and the copy.
- Console 2026-10-31 (`ed77021`): opening the replay editor's keyframe settings writes `FOVKeyframeSetting` to group
  `0x1005f51560` about thirty times, every one `changed 0`, and the Advanced Edit shows no camera/FOV/speed/roll or effect
  option (also with `local_native_settings=0`). A diagnostic build logged every refusal as `(same)`, no missing key:
  the cause was elsewhere (`ui_pause_tabs.md`, watch_tabs), and the diagnostic was removed.
