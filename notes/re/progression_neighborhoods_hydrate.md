# Neighborhoods: offline district records (Update 1.29)

ReSkate: `Extension/Progression/local_neighborhood_runtime.cpp` (`hydrate_neighborhoods`, `apply_neighborhood_profile`),
`Engine/Game/Abi/native_data.cpp` (model functions), entries `addr::engine::model_find` (`0x19193b0`),
`location_owner` (`0x71f4288`), `reference_type` (`0x7493030`), `profile::model_value_contract` (`0x19190b0`).
Confidence `probable` (static only). IDA ea = offset + `0x400000`; renamed in IDA.

| Name | IDA ea | Offset (`addr.h`) | Role |
|---|---|---|---|
| `rs_model_find` | `0x1be5c50` | `0x17e5c50` (site `model_find`) | `(model, TypeInfo *, u64 hash, u32 0, u8 0)` → context or 0 |
| `rs_model_value` | `0x1bf7f30` | `0x17f7f30` (site `model_value`) | `(model, context, 0, 0)` → value * (already in `progression_challenge_catalog_natives.md`) |
| `rs_location_owner` | `0xca2d798` | `ADDR_LOCATION_OWNER 0xc62d798` | global pointer; district list context at `+0x28` |
| `rs_reference_type` | `0xca099e8` | `ADDR_REFERENCE_TYPE 0xc6099e8` | TypeInfo pointer; array-of-references type at `[ptr] + 0x20` |
| `rs_context_model_offset` | `0xca089f8` | `ADDR_CONTEXT_MODEL_OFFSET 0xc6089f8` | u32 set at run time (`0xffffffff` in the file): model = `*(context + u32)` |
| `rs_neighborhoods_on_response` | `0x224fde0` | — | game's own district handler (evidence only) |

First bytes of the two sites (32 checked by the plugin):
- `model_find`: `48 85 f6 0f 84 0a 01 00 00 55 48 89 e5 41 57 41 56` (`test rsi,rsi; jz` before the prologue).
- `model_value`: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec`.

## Evidence

1. `rs_model_find` is the only function under 0x400 bytes holding both `0x9e3779b9` and the `+0xee8` bucket array with
   the `+0xf20`/`+0xf38` lock choice by the flag argument: same body as PC `0x1419193b0` (`[type] → u32 id`, buckets
   `+0xee8`, count `+0xef0`, node next `+0x30`, inner key `hash ^ (0x9e3779b9 * u32 + (hash << 6) + (hash >> 2))`).
   `sub_25C2D50` calls it as `rs_model_find(model, &rs_neighborhood_record_type, djb2(id), 0, 0)`.
2. `ADDR_MODEL_GET` (`0x1b87ae0`) returns `map<int, ctx>[hash][5]`, i.e. the **context**. Both district functions read
   the model as `*(ctx + (u32) rs_context_model_offset)`. Console log 2026-10-18: `get(0xbf0f9789)` = `0x102e3ffa30`,
   the same pointer as the client context, so the old scan read the context as a model (`count 1065120`, rejected).
3. `rs_neighborhoods_request` (`0x2200c40`) is only called as `rs_neighborhoods_request(rs_location_owner, …)`
   (`sub_25C2C70`, two native adapters at `0x2f8b3c0` / `0x2f8b3e0`). Its response lambda `rs_neighborhoods_on_response`
   receives the same owner and does, per district: `rs_model_create(model, &rs_neighborhood_record_type, djb2(id), 0, 0, 2)`,
   fills a 0xc0 record, then `rs_model_publish_value(model, [owner + 0x28], [rs_reference_type] + 0x20, &array)` with an
   array of 16-byte `{CString, context}` entries: the same calls ReSkate makes (owner list `+0x30` on PC, `+0x28` here).
4. Record layout, from the stack record built in `rs_neighborhoods_on_response` (`rbp-0xf0`): CString `+0x00 +0x08 +0x10
   +0x20 +0x30 +0x80 +0x88 +0x98`, arrays (`ADDR_EMPTY_ARRAY`) `+0x18 +0x28 +0x48 +0x90`, u32 `+0x38`, u8 `+0x3c`,
   zero `+0x40`, `+0x50..+0x79`, `+0xa0..+0xbf`. The id is assigned to `+0x88` (`sub_16EAB20(v129, id)`), as on PC.
   ReSkate fields (`+0x20/+0x30/+0x80/+0x88` strings, `+0x38` progression hash, `+0x3c/+0xbc/+0xbd` flags,
   `+0x68/+0x74` ranks, `+0x78` at_max, `+0x90` levels) fall on the same offsets. No constructor call needed.
5. Key hash: djb2 with xor (`h = h * 33 ^ c`, seed 5381), inlined in both functions, = ReSkate `native_name_hash`.

## The old `models_publish` hook was wrong

`ADDR_MODEL_PUBLISH` (`0x2308ce0`, IDA `0x2708ce0`) is a 3-argument protobuf response handler (`a1+24` context,
`***a3` messages), not a model publish. The hook declared 4 arguments with a `uint32_t` second one (truncated on
forward) and its type test never matched. Removed. The real publish is `rs_model_publish_value` (`0x1bd42a0`).

## Plugin (`unlock_neighborhoods=1`)

Client tick, every maintenance pass until done once for the current owner: `owner = [ADDR_LOCATION_OWNER]`,
`list = [owner + 0x28]`, model from the context. List empty (count at `elements - 4` = 0) and no record found → the four
records are created (ids `neighbourhood_rank_entertainment|financial|historic|stadium`, names at `+0x80`), unlocked,
rank 10, then the list is published. Records found → copied, unlocked and published again. ReSkate's model write lock
(`model + 0xf20`) is not taken: the lock function is inlined on PS4 and was not mapped.

## Rank shown as 0 (run of 2026-10-23)

The map showed "Tu as atteint le niveau MAX" (at_max = 1) but rank **0**. Record fields, from the reflected field
array at `0xbe2d920` (`{u32 hash, u64 offset, TypeInfo *}`, stride `0x18`, 13 fields): `+0x88 +0x98 +0x80` CString,
`+0xbd +0xbc` bool, `+0xb0 +0xb4 +0xb8` u32, `+0x00` struct (0x40), `+0x40` progression struct (0x40, fields at
`0xbe2d7e0`), `+0x90` array (field index 10), `+0xa8 +0xa0`.

- `sub_2295A40` fills the `+0x40` struct from the server message `m`: `+0x34` (record `+0x74`) = `m[0]` (level),
  `+0x28` (`+0x68`) = level or the pending previous level, `+0x38` (`+0x78`) = `m[0] == m[4]` (level == max level).
  So `+0x74 = 10`, `at_max = 1` are right. `+0x74` has the same field hash `0x2891685a` as the RIP score total.
- `sub_225AC60` publishes the level definitions: `rs_model_field(model, record, 10, -1, 0)` then
  `rs_model_publish_value(model, field, [0xca92960] + 0x20, &array)`. `sub_2295D60` builds the array: 0x20-byte entries
  `{CString +0x00, CString +0x08 (left empty), rewards array +0x10 (0x20-byte entries), u32 level +0x18}`.
- Offline this array is empty, which is the only remaining difference with an online record: the plugin now puts ten
  entries (levels 1..10, empty strings and rewards) at `+0x90` before publishing. Deduced: the rank number is read
  from it. Not validated on console.

## Rank still 0 with the level definitions (build 8f0b50c)

Log: records created at +3.9 s, never republished (rank 10, ten levels kept). Rank still 0 on the map. The district
record only links its progression by id (`+0x30`) and hash (`+0x38` = djb2(id)). `rs_models_response_unknown`
(`0x2708ce0`) creates one generic progression record (`ADDR_RIP_SCORE_TYPE`, the RIP score type) per id sent by the server,
key djb2(id). Offline, `neighbourhood_rank_*` records never exist. Deduced: the map reads the level there. The plugin now
publishes the four ids through `rs_rip_score_context` (find or create by id) with level 10 (`+0x64`, `+0x5c`), total = cap = 1.
Not validated on console.

## Still 0 with the progression records (build 95a4a35)

`neighborhood ranks published at level 10: 4/4` in the log, map still 0. UI natives (rows `0xc5c44d0..`, stride 0x70,
function at `+0x58`): `sub_25C2C90(Id)` returns the district record context (`rs_model_find` on the record type), so the
UI binds the record's own fields. Still 0 in the record: the XP fields of the `+0x40` struct (`sub_2295A40`: `+0x70`
current = `m[2]`, `+0x6c` next = `m[6]`, `+0x58`/`+0x60` previous copies). Deduced (not proven): the rank shown counts the
level definitions (`+0x90`, u32 `+0x18`) the XP reaches. The plugin now sets the four XP fields to 10.
