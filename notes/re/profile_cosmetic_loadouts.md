# Cosmetic presets: load_cosmetic / save_cosmetic (Update 1.29)

ReSkate: `Extension/Customization/local_customization_runtime.cpp` (`load_cosmetic_hook`, `save_cosmetic_hook`,
`read_cosmetic_recipes`), entries `addr::profile::load_cosmetic_contract`, `save_cosmetic_contract`,
`copy_cosmetic_contract` (`Engine/Game/Build/20260929/profile.h`). Inventory entry #10.

IDA base `tools/ida/eboot_129.i64`, module offset = IDA ea - `0x400000`. Renamed `rs_*` in IDA.

## Functions — confidence `probable` (static only)

| Name (IDA) | IDA ea | Offset | PC | Signature (System V) |
|---|---|---|---|---|
| `rs_load_cosmetic` | `0x1f6e7f0` | `0x1b6e7f0` | `load_cosmetic` `0x531080` | `bool (char **preset, vector<Recipe> *defaults)` |
| `rs_save_cosmetic` | `0x1f74a80` | `0x1b74a80` | `save_cosmetic` `0x5372c0` | `(manager, Record *record, const char *id, const char *reason, bool changed_only)` |
| `rs_save_loadout_send` | `0x1f6bc50` | `0x1b6bc50` | `0x140535e50` | builds `dingo.services.character.common.v1.Loadout`, sends `saveLoadout` |
| `rs_save_cosmetic_done` | `0x1f8aff0` | `0x1b8aff0` | — (lambda; PC `copy_cosmetic` `0x525080` inlined) | `(functor{vtbl, Record*} *, Error *, shared_ptr<Response> *)` |
| `rs_recipe_body_assign` | `0x1f341e0` | `0x1b341e0` | — | `(RecipeBody *dst, const RecipeBody *src)` deep copy |

First 32 bytes: `src/build/ps4-1.29/addr.h` (`load_cosmetic`, `save_cosmetic`, `save_cosmetic_done`, `recipe_body_assign`).

## Proof

- `rs_load_cosmetic`: only PS4 user of `"loading_loadout"`; PC `"loading_loadout"` (`0x146086fe8`) is used at
  `0x140531952`, inside `load_cosmetic`. Same start: `return 0` if `**preset == 0` or the vector is empty, then the
  character cache of `rs_backend…(qword_CAA09C8)` looked up by djb2 of the id.
- `rs_save_loadout_send`: only PS4 user of `"saving_loadout"`, `"Unable to get Customization Loadout Manager"` and
  `"Unable to find DingoAmpCharacterLoadout"`; on PC the same three strings are in `0x140535e50`, which PC
  `save_cosmetic` calls at `0x14053750d`.
- `rs_save_cosmetic`: a caller of `rs_save_loadout_send` with PC `save_cosmetic`'s start: if `changed_only` and the
  record's recipes (stride 0x28, `0xCCCCCCCCCCCCCCCD` division) equal its baseline at `+0x20` (resource pointer then
  body compare `0x24e37d0`), return. Then it passes the callback functor (vtable `0xbd7af68`, captures the record).
- `rs_save_cosmetic_done`: slot +0x10 of vtable `0xbd7af68`. If `error+0x20 == 0`, it assigns the record's current
  vector to the vector at `record+0x20` (allocator `record+0x38`), with the element copy `0x1f77fc0`/`0x1f341e0`. Nothing
  else (frees the error text and the response).
- `rs_recipe_body_assign`: copies scalars, items (via `0x1f4b870`: `strlen` + CString assign `0x16eab20` of the asset,
  params copy, then the 8-byte hash+slot), transient mask, word `+0x18` and flag `+0x1c` of the body.
- Template key/version: the serializer reads `resource[7]` (`+0x38`, 8 bytes) into the protobuf Recipe template field
  (`+124`): same `+0x38`/`+0x3c` as ReSkate.

## Layouts

- Recipe (0x28): resource `+0`, scalars `u32[]` `+8`, items `Item[]` `+0x10`, transient mask `u32[]` `+0x18`, word
  `+0x20`, flag `+0x24`. Same as ReSkate `CosmeticNativeRecipe`. Empty array = `ADDR_EMPTY_ARRAY`.
- Array: pointer to the first element, count `u32` at `-4` (bit 31 masked).
- Item (0x18): asset `char*` (CString), params `u32[]`, hash `u32` (ReSkate `cosmetic_hash` of the asset), slot `u32`.
- Record: current `vector<Recipe>` `+0`, baseline `vector<Recipe>` `+0x20`.

## Plugin use (`local_loadouts=1`)

Game functions are called from inside the two hooks, on the game's calling thread (user-approved exception, as ReSkate).

- Save: reads the record into a blob, stores it (`cosmetic_loadouts`, ReSkate recipes JSON, recipe_format 1), then calls
  `rs_save_cosmetic_done` with a success error so the baseline is updated, and does not call the native save. Refused
  (native save called): database not loaded, unreadable record, item with a hash but no asset name (ReSkate resolves it
  through the cosmetics catalog, not ported). RIP Card recipe alone: refused, as ReSkate.
- Load: no saved preset → native. Saved → recipe count, template key/version and scalar count must match the game's
  defaults; each default slot takes the saved item of the same slot, else keeps its default; all data is copied into a
  temporary arena and given to `rs_recipe_body_assign`. On refusal the preset is blocked for saving this session
  (ReSkate `blocked_loadouts`) and the load returns false (game shows the default).
- Not ported: catalog checks (item not installed / wrong category), held slots, starter-from-expression.
