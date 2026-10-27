# Challenge (activity) owner and catalog natives (Update 1.29)

- Reference: `addr::local_challenge::challenge_owner_vtable` (PC `0x6089158`), `challenge_context` (`0x73c7cb0`),
  `challenge_owner_offset` (`0x7201838`); `addr::profile::challenge_select_contract` (`0x79c160`),
  `challenge_lookup_contract` (`0x7905b0`).
- ReSkate: `Extension/Progression/local_challenge_runtime.cpp` (`challenge_owner`, `hydrate_challenge_catalog`).
- Method: PC callers of the reference functions (objdump of the reference `Skate.exe`) → their Flow reflection record
  (qword ref to the native at record `+0x60`) → same header + GUID in the eboot (layout in
  `global_offline_online_enabled.md`). Record pointers in the eboot are unrelocated offsets: IDA ea = value + `0x400000`.

## Flow records — confidence `sûr` (identical header + GUID)

| Native | PC native / record | Header, GUID | PS4 record (IDA) | PS4 native (IDA) |
|---|---|---|---|---|
| select (calls `challenge_select`) | `0x140811240` / `0x147f14d50` | `e20ea96f 0d030800`, `8d2e1f25 e49ec949 96e63ab0 3523f0b1` | `0xc574d98` | `0x24bef90` |
| lookup (calls `challenge_lookup`) | `0x1407fe930` / `0x147f14e30` | `ee13cdfb 0d030800`, `2d9d3316 221b6b47 bfab7146 2541b5b2` | `0xc574cb8` | `0x24be9c0` |
| begin (calls `0x1407ab040`) | `0x1407a6970` / `0x147eebee0` | `24c2cc88 0d030800`, `dbfbc9a9 a4caee40 8ba98d01 1ec4bd44` | `0xc54e4f0` | `0x2440fb0` (= a caller of `rs_challenge_begin`) |
| end (calls `0x1407ab290`) | `0x1407a7a20` / `0x147eebbd0` | `9389c41c 0d030800`, `ab397619 047a654b a4396718 d42a256d` | `0xc54e5d0` | `0x2441ea0` (= a caller of `rs_challenge_end`) |

The begin/end rows cross-check `progression_challenge_requests.md` (same functions found from the strings).

## Owner — confidence `probable` (decompiled natives only, no console probe yet)

Both PS4 natives (decompiled `0x24bef90`, `0x24be9c0`):
`ctx = [fs:0 - 1168]` (thread-local game context, as in `rs_challenge_begin`), `owner = ctx + dword [0xca39a60]`
(registered offset, = PC `challenge_owner_offset`), used only if `byte [owner + 0x270] != 0`.

| Field | PC (ReSkate) | PS4 1.29 |
|---|---|---|
| ready byte | `+0x268` | **`+0x270`** (`[ctx + off + 624]`) |
| activity map buckets / count | `+0x38` / `+0x40` | `+0x38` / `+0x40` (lookup inlined in `0x24be9c0`: djb2 `5381`, `h = c ^ (h*33)`, `buckets[h % count]`, node `{key char*, value, next}`, end sentinel `buckets[count]`) |

- `0x24bef90` calls `0x23df930(owner, a1, a3)` = `challenge_select` (PC `0x79c160`), not decompiled yet.
- Offset global: IDA `0xca39a60` → module offset `0xc639a60`.
- Not checked yet: owner vtable, `+0x18` backlink, `+0x60` type map, `+0x100` neighborhood index, `+0x1a8` model manager
  (all from ReSkate), and whether `ADDR_CLIENT_CONTEXT` gives the same context as `[fs:0 - 1168]`.
- Renamed in IDA (2026-10-14): `rs_flow_challenge_select` `0x24bef90`, `rs_flow_challenge_lookup` `0x24be9c0`,
  `rs_challenge_select` `0x23df930`, `rs_challenge_owner_offset` `0xca39a60`.

### Run (CI build of 68c45e1, 2026-10-14) — console log — owner `validé console`

Read in the log (second boot; the first boot of the same build stopped on the splash before the first client tick, then
the game started normally on relaunch, cause unknown, see below):
- `+2653 ms` `tls ctx 0x102e3ffa30, client ctx 0x102e3ffa30 (same), owner 0x102e432090, ready 0, buckets 0x0, bucket count 0`
- `+11445 ms` (splash, state 8 → 9) `ready 1, buckets 0xc5fa450, bucket count 1`, then `0 entries`
- `+29756 ms` (level change to DingoLevel_Root) `ready 0`; `+33934 ms` `ready 1`, same buckets, `0 entries`
- Same owner address for the whole session. Database after the run: `play_events` both at count 4, nothing else.

Deduced:
- `[client + ADDR_CLIENT_CONTEXT]` is the same context as TLS `[fs:0 - 1168]`: the owner can be computed from the tick.
- Ready byte `+0x270` follows level loads (0 while loading, 1 once loaded).
- `0xc5fa450` (renamed `rs_eastl_empty_buckets`, `{0, ~0}`, xrefs from many hash maps) is the shared empty bucket array:
  the activity map is constructed but nothing is inserted offline, as the empty map on the photo already suggested.
- First boot stall: the log stops after `OrbiSkate Loaded`, no `save db: OK`, no tick; not reproduced on relaunch.

## `rs_challenge_select` (`0x23df930`, offset `0x1fdf930`) — hooked (2026-10-18), confidence `probable`

First bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec 98 00 00 00` (20 displaced, no RIP use), then
`48 8b 05` (stack guard). Callers: `rs_flow_challenge_select` and two adapters `0x2b4fa70` / `0x2b4fae0`, all
`rs_challenge_select(owner, char **id)`.

Body: a global settings byte (`[obj + 118]`) or a catalog **miss** (djb2 lookup in `owner +0x38/+0x40` inlined, PC
`challenge_lookup_contract` `0x7905b0`) → builds the activity from the authored prefab: two anonymous
`rs_model_create` (ActivityData, CriterionGroup), id copied, names `"default"`, publish, `[owner+0x148]` = handle,
returns 1. A hit → `sub_23E0200` / `sub_23E0690` with the catalog entry, returns 0.

ReSkate (`challenge_select_hook` + `challenge_lookup_hook`) forces the miss for local challenges (their catalog entries
have no goal/rule data). The lookup is inlined here, so the plugin swaps `+0x38/+0x40` for an empty one-bucket map
during the call, then restores them. Console test 2026-10-18: challenges could not be started and no begin request was
logged; the select log line says whether the UI reaches this function.

Prefab path layout (Hex-Rays, 2026-10-27): the ActivityData value on the stack gets the id at `+0x10` (copied from `*a2`),
the group handle at `+0x30`, `"default"` at `+0x38` (field 1, title) and `+0x40` (field 2, description); the new
ActivityData handle is published into `[owner+0x148]` (uint64) and stored at **`[owner+0x150]`** (`a1 + 336`,
`ADDR_CHALLENGES_SELECTED`). Console 2026-10-27: the challenge screen showed "ERR default" once a local challenge was
selected. Plugin (`name_selected`, right after the native in the hook): `model_field(mgr, [owner+0x150], 1|2)` then
publish our catalog's `title_key` / `description_key` (ReSkate repairs only the description, whose PC placeholder is the
id). Console 2026-10-27: the title then read "Bienvenue au camp", with "ERR" above it: the prefab value also leaves the
kind handle (field 13, `+0x8`, `rs_uint64_type` per the reflected records) at 0. The plugin publishes our catalog's
kind (`owner+0x60` map, by type name) there too. Not tested.

Not ported: the neighborhood index (`owner+0x100`, inlined insert, see `progression_challenge_catalog_natives.md`), used
by the per-neighborhood counts and lists.
