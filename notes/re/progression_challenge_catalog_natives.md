# Challenge catalog natives: model functions, TypeInfos, map insert, dispatch (Update 1.29)

- Reference: ReSkate `hydrate_challenge_catalog` (`Extension/Progression/local_challenge_runtime.cpp`),
  `addr::local_challenge::*` (`Engine/Game/Build/20260929/local_challenge.h`), contracts in `profile.h`.
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (IDA ea = module offset + `0x400000`). PC: objdump / byte reads of the
  reference `Skate.exe` (image base `0x140000000`).
- In `addr.h` since 2026-10-14 (`ADDR_*_TYPE`, `ADDR_CHALLENGE_SITES`): called by `hydrate_challenges` (main.c),
  `local_challenges=1`. Not tested on the console yet. Confidence per table.

## TypeInfos — confidence `sûr` (same TypeInfoData hash and size as PC)

PC: each TypeInfo is filled by an initializer `lea rdx, data; mov r8d, 0x20; lea rcx, typeinfo; call 0x143dd5640`
(e.g. `0x14591d9f0`); the data starts `{u32 hash, u16 flags, u16 size}`. PS4: the only occurrence of each hash in the
eboot is a data record whose only xref is a static initializer `lea rax, data` / `mov cs:typeinfo, rax` in
`sub_2BEC3E0`, as for `rs_neighborhood_record_type`.

| Name (IDA) | PC TypeInfo / data | Hash, size | PS4 data | PS4 TypeInfo (IDA) |
|---|---|---|---|---|
| `rs_activity_data_type` | `0x7223880` / `0x7f16190` | `0xff068eed`, `0x60` | `0xc5715c8` | `0xca5fae8` |
| `rs_activity_kind_type` | `0x72238e8` / `0x7f16120` | `0x619eaefd`, `0x10` | `0xc571678` | `0xca5fb58` |
| `rs_criterion_group_type` | `0x7223940` / `0x7f160b0` | `0xf36c3300`, `0x20` | `0xc571728` | `0xca5fb20` |
| `rs_criterion_type` | `0x72239f0` / `0x7f16040` | `0x4b8a302f`, `0x50` | `0xc5717d8` | `0xca5fb90` |
| `rs_activity_list_updated_type` | `0x7223fe8` / `0x7f159b0` | `0x07f3a621`, flags `0x8045` | `0xc572200` | `0xca5fd18` |
| `rs_challenge_counts_type` | data `0x7f15390` | `0x997fb20d`, `0x14` | `0xc572ba0` | `0xca5ede0` |

Cross-check: `rs_challenge_select` (PS4 `0x23df930`, PC `0x79c160`) creates the same two types in the same order
(PC `activity_data` then `criterion_group`, PS4 `0xca5fae8` then `0xca5fb20`).

## Primitive types — confidence `probable` (from usage, no hash)

| Name (IDA) | PC | Evidence |
|---|---|---|
| `rs_uint64_type` `0xccb5c78` | `engine::uint64_type` `0x765daa8` | `rs_challenge_select` publishes `[owner+0x148]` with it, PC `0x14079c31d` uses `uint64_type` at the same place |
| `rs_string_type` `0xccb68b8` | `engine::string_type` `0x765dcc0` | `rs_challenge_add_kind` publishes a copied C string into field 1 with it |
| `rs_bool_type` `0xccb6960` | `engine::bool_type` `0x765d8e8` | `sub_23DDEF0` publishes Criterion field 11 with it (ReSkate: field 11 = complete, bool); 2431 xrefs |

## Functions — confidence `probable` (same calls and arguments as the PC code, not called on console)

| Name (IDA) | IDA ea | 16 first bytes | PC reference | Signature (System V) |
|---|---|---|---|---|
| `rs_model_create` | `0x1bef980` | `554889e54157415641554154534881ec` | `model_create_contract` `0x1918860` (called through `0x141912a00`) | `(mgr, type, -1, -1, 0, 1)` → handle |
| `rs_model_publish_value` | `0x1bd42a0` | `554889e54157415641554154534883ec` | `publish` (`0x141924850`) | `(mgr, handle, type, data*)` |
| `rs_model_field` | `0x1be7a70` | `554889e54157415641554154534883ec` | `card_model_field_contract` `0x1917db0` | `(mgr, handle, index, -1, 0)` → field handle |
| `rs_model_value` | `0x1bf7f30` | `554889e54157415641554154534883ec` | `model_value_contract` `0x19190b0` | `(mgr, handle, 0, 0)` → value* |
| `rs_challenge_map_insert` | `0x2266270` | `554889e54157415641554154534883ec` | `challenge_insert_contract` `0x6c4df0` | `(result*, map, &key, &handle)`: result first, no hint argument (PC: `(map, result, 0, &key, &handle)`) |
| `rs_challenge_dispatch` | `0x516c3a0` | `554889e5415741564154534883ec304c` | `challenge_dispatch_contract` `0x27f5060` | `(context = [owner+0x18], type, &payload, options {u32 0, u32 1, u32 0}, 0)` |
| `rs_challenge_add_kind` | `0x23dcd30` | `554889e54157415641554154534881ec` | real kind insertion near PC `0x14078d960` | maps `DingoChallengeType_<name>` to 0..7, create + publish + `rs_challenge_map_insert(owner+0x60)` |
| `rs_challenge_catalog_receive` | `0x24105d0` | `554889e54157415641554154534881ec` | real catalog handler | creates ActivityData + CriterionGroup, fields 5/14/17, index `+0x100`, dispatch |

`rs_model_publish_value` is not `ADDR_MODEL_PUBLISH` (`0x2308ce0`, IDA `0x2708ce0`), which the neighborhood unlock
hooks; their relation is not checked.

## Owner fields seen in these functions

| Field | PC | PS4 1.29 |
|---|---|---|
| context backlink | `+0x18` | `+0x18` (`[owner+0x18]` passed to dispatch) |
| activity map | `+0x38` | `+0x38` (probe validated on console) |
| kind map | `+0x60` | `+0x60` (`rs_challenge_add_kind`: buckets `+96`, count `+104`) |
| neighborhood index | `+0x100` | `+0x100` (buckets `+256`, count `+264`, size `+268`, rehash threshold `+280`, load factors `+0x110`/`+0x114`) |
| selected criterion group | `+0x148` | `+0x148` |
| model manager | `+0x1a8` | **`+0x1b0`** (`*(a1 + 432)`) |
| ready byte | `+0x268` | **`+0x270`** |

## Open: the neighborhood index insert is inlined on PS4

PC calls `challenge_index_insert` (`0x780910`) and `challenge_index_append` (`0x411340`). In `rs_challenge_catalog_receive`
both are inlined: node allocated with `off_C5FA468(allocator, 48, 8, 0, 0)`, layout `{char *key, u64 *begin, *end,
*capacity, allocator, next}` (next at `+40`), djb2 hash, rehash through the prime table `qword_A645FC0`, then
`sub_2260110(result, owner+0x100, &key, hash)` (find) and an inlined vector push_back. No out-of-line copy found yet.
ActivityData field indexes: resolved below, no conflict (the game writes other fields than ReSkate).

## Reflected field records — confidence `sûr` (identical on PS4 and PC)

TypeInfo data `+0x60` points to an array of `{u64 name hash, u64 offset, TypeInfo *type}` (PS4: unrelocated module
offset, IDA ea = value + `0x400000`). Dumped with IDAPython on PS4 and from the reference `Skate.exe` file on PC:
every record of ActivityData (18), ActivityKind (2), CriterionGroup (4) and Criterion (12) has the same hash, offset
and type on both (primitive types map to `rs_string_type` / `rs_bool_type` / `rs_uint64_type`, which raises those three
to `sûr`). ActivityData index → offset: 0 `+0x10` id, 1 `+0x38` title, 2 `+0x40` description, 3 `+0x0` array,
4 `+0x48` neighborhood, 5 `+0x59` bool, 6 `+0x57`, 7 `+0x58` available, 8 `+0x18` season, 9 `+0x55`, 10 `+0x20` int64,
11 `+0x50` u32 priority, 12 `+0x56` visible, 13 `+0x8` kind handle, 14 `+0x30` criterion group, 15 `+0x5a`,
16 `+0x28` array, 17 `+0x54` bool. The game's own writes (5, 14, 17 → `+0x59`, `+0x30`, `+0x54`) and ReSkate's (7, 12, 14)
are different fields of the same layout: ReSkate's `Data` / `ChallengeCriterionValue` / group / kind structures apply
unchanged.

Other checks (IDA, 2026-10-14):
- Each TypeInfo `+0` is set by its static initializer to its data record (`lea rax, data` / `mov cs:typeinfo, rax`,
  e.g. `0x2bf6535`, `0x2bf7b2e`): the plugin checks `[typeinfo] == data` and the data hash before any call.
- `rs_challenge_add_kind`: kind value `{char *name, u32 kind}`, `rs_model_create(mgr = [owner+0x1b0], &type, -1, -1, 0, 1)`,
  `rs_challenge_map_insert(&result, owner+0x60, &key, &handle)`.
- Dispatch in `rs_challenge_catalog_receive` (`0x24128a9`): `rdi = [owner+0x18]`, `rsi = &rs_activity_list_updated_type`,
  options qword `0x100000000` + dword 0 = `{0, 1, 0}`, `r8 = 0`.

## Plugin use (`addr.h`, module offset = IDA ea - `0x400000`)

| addr.h | IDA ea | Module offset |
|---|---|---|
| `ADDR_CHALLENGE_SITES` `model_create` | `0x1bef980` | `0x17ef980` |
| `model_publish_value` | `0x1bd42a0` | `0x17d42a0` |
| `challenge_map_insert` | `0x2266270` | `0x1e66270` |
| `challenge_dispatch` | `0x516c3a0` | `0x4d6c3a0` |
| `ADDR_ACTIVITY_DATA_TYPE` / data | `0xca5fae8` / `0xc5715c8` | `0xc65fae8` / `0xc1715c8` |
| `ADDR_ACTIVITY_KIND_TYPE` | `0xca5fb58` / `0xc571678` | `0xc65fb58` / `0xc171678` |
| `ADDR_CRITERION_GROUP_TYPE` | `0xca5fb20` / `0xc571728` | `0xc65fb20` / `0xc171728` |
| `ADDR_CRITERION_TYPE` | `0xca5fb90` / `0xc5717d8` | `0xc65fb90` / `0xc1717d8` |
| `ADDR_ACTIVITY_LIST_UPDATED_TYPE` | `0xca5fd18` / `0xc572200` | `0xc65fd18` / `0xc172200` |

The 32 first bytes in `ADDR_CHALLENGE_SITES` were read with IDAPython (`ida_bytes.get_bytes`) and compared by script.

## Neighborhood index insert — found (2026-10-18), confidence `probable`

`sub_2260110` (offset `0x1e60110`, site `challenge_index_insert`) = PC `challenge_index_insert` (`0x780910`):
`(u64 *result, map = owner + 0x100, char **key, u64 djb2(key))`, find-or-insert: on a miss it rehashes if
`size + 1 > [map+0x18]` (prime table `qword_A645FC0`), allocates the 48-byte node with `off_C5FA468(map+0x20, 48, 8, 0, 0)`,
clones the key (`sub_16EA820`), zeroes `+0x08..+0x2f` and links it. `result[0]` = node. Two callers, both in
`rs_challenge_catalog_receive`, which then pushes the activity handle into the node's vector (`begin +8`, `end +0x10`,
`capacity +0x18`, allocator `+0x20`) inline, growing it ×2 with `off_C5FA468(node+0x20, 8n, 8, 0, 0)` and freeing the
old buffer with `off_C5FA470(node+0x20, old, bytes)`. First bytes `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec`.

Game allocator function pointers (RW data, set at run time): `off_C5FA468` (offset `0xc1fa468`, alloc),
`off_C5FA470` (`0xc1fa470`, free). The plugin calls the insert, then does the same push_back
(`index_challenges` in `challenges.c`). Console test 2026-10-18 before this: neighborhoods unlocked, challenges shown
at max level but impossible to start, and no `challenge select` line in the log.
