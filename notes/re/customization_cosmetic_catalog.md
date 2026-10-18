# Cosmetic catalog and inventory (work in progress) — confidence `à vérifier`

Needed by the object browser (`Extension/Objects/local_object_runtime.cpp` waits for the published inventory and lists
owned build-kit items) and by card customization (owned items). Reference: `local_cosmetic_catalog.cpp`,
`local_customization_runtime.cpp` (`refresh_cosmetic_catalog`, `publish_cosmetic_catalog`, `publish_cosmetic_inventory`).

## PC facts (Skate.exe, objdump)

- `engine::cosmetics_manager` `0x1471ee610`, created by `0x14054b8d0`: allocation `0xb0`, vtable `0x146089cc8`,
  two EASTL hash maps: buckets `+0x30` (initial `0x147139f98`, the empty-bucket array), bucket count `+0x38` = 1,
  element count `+0x3c`, load factor `+0x40` = 1.0f, growth `+0x44` = 2.0f; second map `+0x78..+0x8c`; ready byte `+0xa8`.
- `0x14054c040`: `mov rax, [cosmetics_manager]; ret`, followed by `0x14054c050` returning `[0x1471ee620]`; `0x14054c060`
  walks the first map (`[rcx+0x30]`, `[rcx+0x38]`, `[rcx+0x3c]`) and appends each node's u32 hash to a vector.
- Node: `+0` u32 hash, `+8` asset (tag bit 2), `+0x10` next. Asset: `+0x38` key CString, `+0x48` hash, `+0x20` category
  array (8-byte refs), `+0x4c` sort priority. Category: `+0x28` name, `+0x38` hash; build-kit items are in `bkobjects`.
- OwnableData manager `0x1471f5ee0` (vtable `0x1460d2600`), inventory manager `0x1471f4278` (vtable `0x1460d20e8`):
  each vtable has 2 code references (constructors at `0x1406cadea`/`0x1406cd53f` and `0x140695e90`/`0x140698e2d`).

## PS4 search so far

- Hash `0xa006917d` (PC constant next to the manager code): 7 PS4 functions, all ECS component definitions
  (`0x781CD0FA006917D` at `+8`), not the manager.
- No PS4 function matched the constructor shape (1.0f at `+0x40` and `+0x88`, `+0xa8`, `0xb0`) nor the getter pair
  (`[g]`, `[g+0x10]`): the constructor is probably inlined. Next: from the PS4 load_cosmetic path (`rs_load_cosmetic`
  `0x1f6e7f0`, `profile_cosmetic_loadouts.md`) or the CAS UI code that walks the first map.
