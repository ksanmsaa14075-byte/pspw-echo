# multiplayer: local player / local skater lookup — 1.29

- Reference: `Extension/Multiplayer/Remote/native_skater.cpp` `capture_local`: `client` (vtable `addr::engine::client_vtable`),
  `context = [client+8]`, `manager = [context + u32 addr::engine::context_player_manager_offset]` (vtable `local_player_manager_vtable`),
  players vector `[manager+0x4c8, +0x4d0)` (exactly one), `player` (vtable `local_player_vtable`, `+0x44` = 0, `+0x45` = 1),
  `entity = [player+0xb8]`, `component = [entity+0x628]`.
- Tool: IDA 9.4 MCP. Offset `addr.h` = IDA ea - `0x400000`.

## Result — confidence `probable` (manager chain), `à vérifier` (player -> entity link), not validated on console

Existing named function `rs_player_info_local` (`0x2279490`, `addr.h` `0x1e79490`, wrapper for PC `0x1406da310`) already walks the chain.
Decompile (1.29):

```
ctx  = find(map at 0xc9ff020/0xc9ff030, key 0xBF0F9789)[+0x28]       ; game context by type hash (client+8 gives it directly)
mgr  = *(u64*)(ctx + (u32)dword_CC11A40)                              ; dword_CC11A40 -> addr.h 0xc811a40 = context_player_manager_offset
begin = *(u64*)(mgr + 0x4c8), end = *(u64*)(mgr + 0x4d0)              ; same offsets as PC
for p in [begin, end): if (u32)(*p + 0x40) == 0  -> local player      ; PC checks bytes +0x44 / +0x45 instead
info = *(u64*)(player - dword_CBF6B70 + dword_C52B410 + 0xf8)         ; secondary-base adjustment through two globals
```

| Item | IDA / offset | Status |
|---|---|---|
| `context_player_manager_offset` (u32 global) | `dword_CC11A40` = IDA `0xcc11a40`, `addr.h` `0xc811a40` | `probable` |
| players vector | `manager+0x4c8` / `+0x4d0` | `sûr` (read by `rs_player_info_local`) |
| local player test | `u32 [player+0x40] == 0` | `probable` |
| `client+8` = context | `runtime_client_tick.md` | `sûr` |
| player -> skater entity | PC `[player+0xb8]` | **not located** (the player pointer in the vector is a secondary-base pointer on PS4: two global offsets `dword_CBF6B70` / `dword_C52B410` are applied to it) |
| entity -> skater component | PC `[entity+0x628]` | **not located** (no store of the component into the entity found, see `multiplayer_entity_spawn.md`) |

## Recommended way to get the local skater (no player / entity offsets needed)

Hook `rs_skater_anim_update` (`multiplayer_skater_anim_update.md`); the local skater is the component with `[component+0x78] != 0`
(physics core). From it: `collection = [component+0x18]`, `entity = [collection]`, `entity vtable = [entity]`,
world matrix at `[entity+0x70] + 0x10 + (byte[+9] + 2*byte[+0xa]) * 0x20` (`multiplayer_entity_transform.md`). This avoids the player chain and works
on whatever entity class is behind it. Probe check: `[[entity+0x70]] == entity`.

## S1 addendum (2026-10-20)

Logged: `[comp+0x78]` (core) is 0 for all 7 components in the S0 session, so the core does not identify the local player in that state; entity vtable is
`0xbd7be50` for all of them (`multiplayer_entity_factory_chain.md`). The player -> entity link is still **not located** statically. Hypotheses to test with a probe
(`à vérifier`): `[entity+0xf8]` (PC owner field; non-zero for the local skater), a scan of the player object found with `u32[+0x40]==0` for a qword equal to a logged
entity, `core != 0` once skating in the world. See `multiplayer_skater_flags.md`.
