# Skater preset slots (1.29)

- Reference: `Extension/Skater/skater_slot_override.cpp`, `addr::skater_slot_override::*`, `addr::engine::settings_lookup`,
  `settings_manager`, `loadout_manager`.
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`).

## Result — confidence `probable`

| Name | IDA ea | `addr.h` | First 32 bytes / evidence |
|---|---|---|---|
| `rs_settings_lookup` (`sub_1B4D340`) | `0x1b4d340` | site `settings_lookup` `0x174d340` | `554889e5…4c8bbf90000000…` |
| `rs_skater_slot_resize` (`sub_1F73370`) | `0x1f73370` | site `skater_slot_resize` `0x1b73370` | `554889e5…4883ec384c8b35a8262d0a…` |
| `rs_skater_slot_select` (`sub_1F6FDE0`) | `0x1f6fde0` | site `skater_slot_select` `0x1b6fde0` | `554889e5…4881ecf8000000…` |
| settings registry | `0xc91b780` | `ADDR_SETTINGS_REGISTRY 0xc51b780` | `rdi` of every lookup |
| DingoSkaterLoadoutSettings TypeInfo | `0xca97f90` | `ADDR_LOADOUT_SETTINGS_TYPE 0xc697f90` | data `0xc5ce550`, size `0x58` |
| its lookup cache | `0xca24b50` | `ADDR_LOADOUT_SETTINGS_CACHE 0xc624b50` | |
| DelMarGameSettings TypeInfo | `0xca99638` | `ADDR_GAME_SETTINGS_TYPE 0xc699638` | data `0xc5d03c8`, size `0x80` |

## Evidence

1. `rs_settings_lookup(registry, type, cache)`: `0x1f6fa36`: `mov rdi, [0xc91b780]; lea rsi, qword_CA97F90; lea rdx,
   qword_CA24B50; call sub_1B4D340; cmp byte [rax+0x51], 0`, after `mov rax, [qword_CA24B50]; test; jz`: the cached object or
   the lookup (hash map `registry+0xc8/+0xd0` keyed by the TypeInfo, the result stored in `*cache`). PC `settings_lookup`
   (`registry+0x70` lock, `+0xc8/+0xd0` buckets in ReSkate's `resolve_slot_type`).
2. Field records (`{hash, offset, TypeInfo}`, found by hash): `0x3ac16662` MinSkaterLoadoutCount `+0x48` int32 (`0xbe367d8`),
   `0x4e26401d` MaxSkaterLoadoutCount `+0x4c` int32, `0x2fe2d03d` ForceOwnMaxSlots `+0x53` bool, `0x320f5d62`
   ShowPrototypeCASSlots `+0x78` bool (`0xbe37d30`), `0xdefcd489` ShowNewCharacterPresetSelector `+0x49` bool: the PC offsets.
   The class TypeInfoData (fields pointer at `+0x38`) of each array gives the two TypeInfos above.
3. Resize `sub_1F73370(manager, count)`: `count = [a1+336]` (`+0x150`), early out when equal, publishes the slot list at
   `[a1+408]` / `[a1+424]` (`+0x198` model, `+0x1a8`): PC `native_resize` (`mov esi, [rcx+0x150]; cmp edx, esi; je`).
4. Select `sub_1F6FDE0(manager, index)`: reads the current slot (`rs_model_value([a1+408], [a1+432])`, `+0x198` / `+0x1b0`),
   saves the previous preset (`rs_save_cosmetic(a1, …, "CAS", 1)`), publishes the index as uint32 at `+0x1b0`, sends
   `"dingo.bi.events.LoadoutSelectEvent"`, then loads the slot with `sub_1F73580`. PC `native_select`.
5. `sub_1F73580` (the old `ADDR_SKATER_SLOT_SELECT`) is the slot load: entry `+64` flag, `"dingo.bi.events.LoadoutLoadEvent"`.
   Calling it as a select is what crashed the old `unlock_slots` path.
6. The selected slot is read without a native (ReSkate `native_selected`): uint32 value of the `+0x1b0` binding, -1 if none.
7. Preset records (used by `worn_items.c`, ReSkate `worn_board` / `worn_outfit`): in `rs_skater_slot_select`, when the previous
   slot `v23` is below `954437177 * ((([a1+32] - [a1+24]) >> 3))` (= count of 0x48 entries), `v28 = [a1+24] + 72 * v23` is passed
   as the `Record *` of `rs_save_cosmetic(a1, v28, id, "CAS", 1)`: entry stride `0x48` from `+0x18`/`+0x20`, and each entry
   starts with the record's current `vector<Recipe>` (`profile_cosmetic_loadouts.md` layouts). Same as ReSkate (`manager + 0x18`,
   `0x48`, `read_cosmetic_recipes(entry)`).

Not validated on console.
