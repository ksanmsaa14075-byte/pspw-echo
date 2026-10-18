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

## PS4 findings (2026-10-18) — confidence `probable`, nothing in `addr.h` yet

Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`); PC `Skate.exe` objdump.

| Item | PC | PS4 IDA ea | Evidence |
|---|---|---|---|
| OwnableData (UI ownable) manager global | `ownable_manager` `0x1471f5ee0` | `qword_CA2E2E0` | `rs_save_loadout_send` `0x1f6bc50` tests it after "Unable to find amp::Hub", as PC `0x140535ee5` |
| its creation | `create_catalog` `0x1406d5db0` (alloc `0x180`, ctor(mem, allocator, service)) | inline in the client UI init `sub_2747400` (realm `0xbf0f9789`): alloc 368 from `qword_C915DF8`, `sub_2269B70(mem, allocator, service)`, only if `sub_1FF5A50(amp hub)` (the `ownable_v1` service) is non-null | offline the service is null, so the manager is never created |
| ctor with a null service | — | `sub_2269B70`: stores the service at `+8`; `0x226a09b: mov rsi,[rbx+8]; test rsi,rsi; jz loc_226C661` skips every subscription | creating it with service 0 is safe, as ReSkate's `create(ui_allocator, 0)` |
| catalog completion | `complete_catalog` `0x1406d32f0` (catalog shared_ptr*, manager**) | `sub_22B52D0` | same body: moves the shared_ptr, reads `manager+0x28`, two calls (`sub_226D170`, `sub_226FE90` ↔ PC `0x1406e9240`, `0x1406e9b60`) |
| OwnableData message block | `message_control_vtable` `0x1460736a8`, block `0x1e8`, allocator at `+0x1e0` | control vtable `off_BE56550`, body vtable `off_BEBDEC8`; block allocated by `off_C5FA460(&allocator_out, 0x1e8, 0)` in `sub_32DB100` (`0x32db9a9`) | the body constructor exists only inline (`0x32db9d4..0x32dbbb2`): replicate it or find another path |
| OwnableData decoder | `decode` `0x142368400` (reader, body) | body vtable slot 3 `sub_414B600(body, reader)` | field switch with tags `0xB2`/`0xBA` (fields 22/23); reader `{bytes, length, offset, ended byte}` (`[rsi]`, `+0x10`, `+0x18`), returns bool; `sub_32DB100` reads a varint length first, as ReSkate's framed messages |
| allocator context of the body | `{adapter, adapter, 0}` | `{alloc, alloc, u32}` copied to `+0x68` and to every string field; strings default to `[qword_C8BBED0]` | |
| installed cosmetics manager | `cosmetics_manager` `0x1471ee610`, vtable `0x146089cc8`, size `0xb0` | `qword_CA25F00`, vtable `off_BD7DFD8`, size `0xb0` (client UI init) | maps at `+0x30` (buckets, `+0x38` bucket count, `+0x3c` count) and `+0x78`, flag `+0xa8`; vtable[0] `0x1fb1340` = lookup by hash (node `{u32 hash, +8 value, +0x10 next}`), vtable[1] `sub_1FB0B50` = list the hashes (uses `+0x3c`); users filter "AllBuildKit" (`sub_2082170`) |

Differences from PC: the value of a PS4 map node is not the PC asset layout (`+0x38` key, `+0x48` hash, `+0x4c` sort,
`+0x20` categories): users read `value+0x54` (byte) and `value+0x28` (reference, `&~4`). Categories are a vector at
manager `+0x58`, each `{+0x20 name, +0x28 native array of item references}` (`sub_1FB0F20`). Key, hash, sort priority
and categories of an item on PS4: still to find (next lead: `sub_1F5E3B0`, which walks an item's `+0x28` list and looks
items up by hash).

## Port (`local_cosmetics=1`, `src/features/profile/cosmetics.c`) — confidence `probable`, not validated on console

Additional evidence used by the plugin:

| Item | PS4 IDA ea | `addr.h` | Evidence |
|---|---|---|---|
| installed asset layout | — | — | category list `sub_1FB0F20` reads item `(ref&~4)+0x48` (hash), like PC; `sub_2520410` reads asset `+0x20` (category refs) and category `+0x38` (hash), like PC. Key `+0x38` and sort `+0x4c` assumed as PC: the plugin checks node hash == asset hash == djb2(key) and category hash == djb2(name) on every item, and turns the feature off on any mismatch |
| UI allocator / flags | `qword_C915DF8` / `dword_C8B67E4` | `ADDR_UI_ALLOCATOR` / `ADDR_UI_ALLOC_FLAGS` | `sub_16D5520(allocator, 368, 16, flags)` before `sub_2269B70` in `sub_2747400` |
| `ui_alloc` | `0x16d5520` | site `ui_alloc` | the teardown `sub_27480F0` frees the manager with `sub_16D5B60([manager+16], manager, 0)`: same allocator |
| default string allocator | `qword_C8BBED0` | `ADDR_STRING_ALLOCATOR` | written to every string field of the inline body constructor |
| inventory manager | `qword_CA2D788`, vtable `off_BD961F0` | `ADDR_INVENTORY_MANAGER(_VTABLE)` | `sub_21F6DD0` (called from `sub_274A6A0` with the services, cosmetics manager and ownable manager): alloc 608, `sub_21F36E0(this, alloc, inventory service → +0x1d0, ownable service → +0x1a8, cosmetics manager → +0x1b0, data model → +0x1c0, ownable manager → +0x1c8)` |
| default-owned consumer | `sub_2245920` | site `inventory_populate` | std::function invoker `(shared {vector*, control}*, inventory**)`: per id, map `+0xf8` (bucket count `+0x100`, count `+0x104`), catalog lookup `[+0x1c8]->vtable[1]`, model `+0x1c0`; releases only a non-null control block. PC `populate_inventory` `0x1406b6b80` does the same with `+0x100`/`+0x1d0`/`+0x1c8` |
| shared control block release | — | — | PS4 calls `vtable+0x10` at the last strong reference and `vtable+0x18` at the last weak one (`sub_226D170`, `sub_2245920`) |

Data: `pc/catalog/cosmetics.py` turns the ReSkateCache content cache into `cosmetics.json` (items' title, description,
rarity, object group and browser category, and the reserved keys), downloaded from orbiskate-assets to
`/data/OrbiSkate/cosmetics.json` and parsed by the save thread (`save_db_cosmetics.c`). Without it nothing is owned (ReSkate
`ownership_unavailable`).

## Console test 2026-10-18 (first `local_cosmetics` build)

Read in the log: `3413 installed item(s) read`, then no manager creation or inventory line; the Object Browser
subscription was queued and never answered. In game: appearance and presets work, the tattoo / accessory / clothing
pages are unlocked but empty.

Deduced: on PS4 the `ownable_v1` and inventory services exist offline (unlike PC), so the client UI init creates the
OwnableData manager and the inventory with them; their requests never get an answer, so the manager has no catalog
(`+0x28` null, zeroed by the constructor at `0x2269bc1`) and the plugin, which left any existing manager alone, never
published. Fix: complete the game's manager (vtable `off_BD9BA30`, `ADDR_OWNABLE_MANAGER_VTABLE`) while `+0x28` is null,
and no service test on the inventory.
