# multiplayer: skater component flags `+0xcf` / `+0xd3` (puppet without physics) — 1.29

- Reference: `skater_entities::physics_c7_setter` PC `0xf9cac0` (byte `+0xc7`, caches `[comp+0x58]`), `physics_cb_setter` PC `0xf9d020`
  (`88 91 cb 00 00 00 c3` = `mov [rcx+0xcb],dl; ret`, `ai_skaters.h`), `physics_source_setter` PC `0xf9cf40` (fed from source data `+0xe0`).
- Tool: IDA 9.4 MCP. Offset `addr.h` = IDA ea - `0x400000`.

## Result

| Field | PC | PS4 | Meaning (decompile) | Confidence |
|---|---|---|---|---|
| `d3` byte | `+0xcb` ("cb") | `+0xd3` | In `rs_skater_component_create` (`0xb99550`): `if ([comp+0x68] != 0) { if ([[comp+0x68]+0x40]==0) return } else if (byte [comp+0xd3] != 0) return;` just before the physics-core build. **`d3 != 0` (and no object at `+0x68`) = create returns without building the core.** The factory (`0xbc52f0`) initialises `+0xd3 = 1`, so a freshly built skater component never gets a core | `sûr` for the read; the setter is a plain store (no function found) |
| `cf` byte | `+0xc7` ("c7") | `+0xcf` | Read in `sub_B9A980` (`if (global bool setting \|\| byte [comp+0xcf]) ...`) and at the top of `sub_B9BAD0` (`cmp byte [rdi+0xcf],0; je skip` = the per-tick pass over the collection is skipped when 0). Factory zeroes bytes `+0xcb..+0xd2` (so `cf = 0` by default) | `probable` for the reads, semantics `à vérifier` |

Logged (`orbiskate.log`, `validé console`): `component #1 ... cf 0 d3 1` and the six skaters created by the game `... cf 1 d3 1`;
`core 0` and no core ever built for any of them in that session. So `cf = 1` is something the game sets on its own non-simulated skaters after creation (or at creation),
`d3 = 1` is the default for all.

## Which functions set them

None found: stores to `[reg+0xcf]` are plain byte writes (87 hits, almost all the unrelated `mov byte [r+0xcf],0xf` of other classes); stores to `+0xd3` were not found in the
component range either (`mov byte [r+0xd3],1` in the factory `0xbc52f0` only). The small stub area `0xb9b9f0..0xb9bcdb` (not made into functions by IDA, I only dumped it with
objdump) holds the getters (`+0xa8 -> +0x78`, `+0x68 -> +0x78`, the hash `0x7ec1bc59` lookup `0xb9ba10`/`0xb9ba60`) and the two setters `0xb9bab0` (`mov [rdi+0xd8],sil`) and `0xb9bac0`
(`mov [rdi+0x98],sil`); no `+0xcf`/`+0xd3` setter there.

## What a remote skater needs

- Keep `d3 = 1` (the default from the factory) so `rs_skater_component_create` never builds a core: nothing to do.
- Write `cf = 1` with a plain byte store (as ReSkate's `c7`) to mirror the game's own non-simulated skaters; verify by reading both bytes back (`cf 1 d3 1`).
- The game's own six no-physics skaters prove the combination `cf=1, d3=1` is stable for a skater entity (no crash in the logged session).

## Local player vs these skaters

`[comp+0x78]` is 0 for all 7 (logged), so the core does not identify the local player in the menu state. The link player -> entity is **not found**
(`multiplayer_local_player.md`). Proposed runtime discriminators, none confirmed: (a) `[entity+0xf8]` (PC `ptr(entity,0xf8)` = owner, ReSkate refuses a spawned
skater whose `+0xf8` is non-zero, so the *local* skater should have it set); (b) a scan of the local player object (`players vector` of
`multiplayer_local_player.md`) for a qword equal to one of the entities; (c) `core != 0` once the player is skating in the world.
Confidence: `à vérifier`.
