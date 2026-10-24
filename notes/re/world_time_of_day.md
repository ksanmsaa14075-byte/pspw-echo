# World: time of day (SubWorldReference layers, 1.29) — confidence `probable`, not tested on console

- Reference: `Extension/World/local_world_layers.cpp` (`seasonal_construct_hook`, `seasonal_destroy_hook`, `seasonal_state`,
  `ensure_seasonal_state`, old time of day first), `Engine/Game/Build/20260929/world_layers.h` (`sites[0..3]`,
  `subworld_reference_vtable` PC `0x63e08c8`, `subworld_event_vtable` PC `0x60863d8`), `Extension/UI/NativeMenu/native_tools_view.h`
  (`time_of_day_keys`: `<map>_tod_1_morning` .. `_tod_7_weathernight`), `Extension/World/console_commands.cpp` (`tod`),
  `Extension/UI/Overlay/skate_menu_world.cpp` (`time_of_day_page`), `skate_menu_addons.cpp` (HOME `##time` tile).
- Note: ReSkate's time of day is not in `world_controls` (that is fog / sky / wind, another feature): it is seven world layers,
  each a `SubWorldReference` entity streaming a bundle `TOD_<n>_<Name>`.
- Plugin: `src/features/world/time_of_day.c` (`time_of_day_hooks=1`), tick from the client tick.
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`). No type name strings for SubWorldReference
  in the eboot: everything below was found from the event hashes and the PC layout.

## Addresses

| Item | IDA ea | `addr.h` | Evidence |
|---|---|---|---|
| `rs_subworld_reference_event` | `0x60530d0` | site `subworld_event` `0x5c530d0` | the only function holding all five event hashes of PC `0x2e7ec60` (`0xce6d3f44`, `0xd27bc17e`, `0x130861e6`, `0x21f3f677`, `0x7c0f6c81`). Same body: load (`0xd27bc17e`) returns when `(+0x148 & 4) == 0 && +0x80 != 0`, otherwise clones the event via `(*event)[+0x18](event, alloc)` into the `+0xb8` list and calls `sub_6052960`; default branch `+0x148 & 1` then `+0xb0` |
| `rs_subworld_reference_vtable` | `0xbfe2198` | `ADDR_SUBWORLD_REFERENCE_VTABLE` `0xbbe2198` | stored at `[entity]` by the constructor (`*(_QWORD *)_RBX = &off_BFE2198`) and the destructor (`0x60524ce`). Slot `+0x30` (`0xbfe21c8`) = `0x5c530d0`, the handler (`ADDR_SUBWORLD_VTABLE_EVENT`). PC has it at `+0x28`: Clang's two destructors |
| `rs_subworld_reference_ctor` | `0x60522b0` | site `subworld_ctor` `0x5c522b0` | the function that stores the vtable; `(entity, info, data)`: `+0x30 = *info`, `+0x38 = data` (`ADDR_SUBWORLD_DATA`, PC `+0x38`), `+0x88 = 0xffff`, `+0x148 &= 0xf8`. One caller, `0x6043586` |
| `rs_subworld_reference_dtor` | `0x60524c0` | site `subworld_dtor` `0x5c524c0` | stores the vtable back first; the deleting destructor `0x6052850` and both secondary-base thunks (`0x6052840`, `0x6052870`, `this - 0x68`) all reach it with the entity |
| `rs_entity_event_vtable` | `0xbf472d8` | `ADDR_ENTITY_EVENT_VTABLE` `0xbb472d8` | the 16-byte event `{vtable, u32 id}` the game builds on the stack before sending an id (`sub_7F02440`: `v105 = &off_BF472D8; v106 = 641512606`); 272 data refs |
| `rs_entity_event_clone` | `0x5893830` | site `entity_event_clone` `0x5493830` | vtable slot `+0x18` (`ADDR_EVENT_VTABLE_CLONE`): allocates 16 bytes, writes the vtable and copies `+8`. Same role as PC `sites[3]` `0x2b88b40`; the handler calls slot `+0x18` |

Entity fields, all read in the PS4 handler / `sub_6052960`, same offsets as PC:
`+0x80` request handle (`ADDR_SUBWORLD_HANDLE`, `if (*(a1+128)) return` in `sub_6052960`), `+0x148` bit 0 loaded
(`ADDR_SUBWORLD_FLAGS`), data `+0xd8` bundle name (`ADDR_SUBWORLD_DATA_BUNDLE`: `sub_6052960` passes `*(data+216)` as the
first field of the streaming request; ReSkate reads the bundle there). **The bundle offset is the least certain item**: the
plugin logs the first 48 bundles it reads, which settles it.

First 16 bytes:
- `subworld_ctor`: `55 48 89 e5 41 57 41 56 41 54 53 48 83 ec 10 4c` (hooked, 15 bytes displaced, no RIP use)
- `subworld_dtor`: `55 48 89 e5 41 57 41 56 41 55 41 54 53 50 48 8d` (hooked, 14 bytes displaced, `lea rip` right after)
- `subworld_event`: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` (called, not hooked)
- `entity_event_clone`: `55 48 89 e5 53 50 8b 0d a8 2f 02 07 48 89 f0 48` (checked only)

## Plugin behaviour

- `hook_time_of_day` (plugin load): checks the four sites, that the vtable slots hold the handler and the clone, then
  hooks the destructor and the constructor (pass-through). Constructor hook: after the original, reads the bundle and keeps
  the entity when its leaf starts with `tod_<1..7>_` (any case). Destructor hook: forgets it, then forwards.
- `time_of_day_tick` (client tick, every 250 ms in a level): ReSkate's rule. Choice `n`: every other time layer unloaded
  first, then `n` loaded once they are fully off (requested and loaded both 0). Default: each layer changed is put back to
  the state it had before the first change. One event per tick; a request not done after 30 s is sent again.
- Not ported: the world-layer catalog and parents (the PS4 has no catalog scan; only the leaf names are used), the per-map
  save (the choice holds for the boot), the lighting tiers' `<tier>_TOD_<n>` layers (not part of ReSkate's seven either),
  multiplayer host control.

## What the first run must tell

- `time_of_day_hooks installed` twice, then `time_of_day: subworld reference ... bundle '...'` lines: readable bundle names
  confirm `+0xd8`. Empty names: the offset is wrong (nothing is sent in that case, the layers are never seen).
- `time_of_day: layers seen 0xfe`: all seven time layers of the level were found.
- After picking a time: `time_of_day: unload layer ...` lines, then `load layer n`, and the sky changes.
