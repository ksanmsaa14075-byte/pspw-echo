# Replay drafts: media catalogue (1.29) — confidence `probable`

- Reference: `Extension/Settings/replay_drafts.cpp`, `Engine/Game/Build/20260929/media_catalog.h`.
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`). PC: `Skate.exe`, objdump.

## Found

| Role | PC RVA | PS4 IDA | `addr.h` | First 32 bytes (PS4) | Evidence |
|---|---|---|---|---|---|
| `lookup(services)` | `0x90c420` | `0x26faf10` `rs_media_catalog_lookup` | `0x22faf10` | `554889e5 41574156 41554154 534883ec 284c8b25 08abb409 4889fb4c 8db79004` | builds the `"catalog"` key (length 7) and binary-searches services `+0x468/+0x470` (32-byte entries, value at `+0x10`) under the mutex at `+0x490`, as PC (`+0x470/+0x478`, `+0x490`). 23 callers read `result+0x68` (catalogue) and `+0x70` (its control block). |
| `user_added(container, &user)` | `0x651bb0` | `0x2154c30` `rs_media_catalog_user_added` | `0x1d54c30` | `554889e5 41574156 41554154 534881ec a8040000 488b05e5 0d0f0a49 89fe4889` | target of the thunk `0x21577f0` (`this - 0x60`), first entry of the vtable of the subobject at container `+0x60` (`0xbd90288`), as PC's listener vtable `[0]`. Reads `[rsi]` = user, then only the engine string at user `+0x18` (`rbx` reused afterwards). Allocates the 0x60-byte catalogue, stores it at container `+0x68` (`0x2157748`) and its control block at `+0x70`. |
| catalogue first-load task | `0x659980` | `0x218b890` `rs_media_catalog_load_done` | — | — | same body: max of the first dword of each 0x130-byte entry, `+0x58` = max + 1, `byte [+0x5c] = 1`. |

Container (`add_container` on PC, `0x279720`) is **inlined** in the backend services constructor `0x3135730` (writes
`ADDR_BACKEND_SERVICES_VTABLE`): control block `{vtable 0xbe45de8, refcounts 1/1}`, object at `+0x10` with vtables
`0xbd90200` (object, `ADDR_MEDIA_CATALOG_CONTAINER_VTABLE` `0xb990200`), `0xbd90258` (`+0x58`) and `0xbd90288` (`+0x60`,
`ADDR_MEDIA_CATALOG_LISTENER_VTABLE` `0xb990288`), then subscribed to `"user_manager"` (`sub_6855C0`). Every path of the
constructor reaches this block (flow graph walked back 8 levels, no branch skips it): unlike PC, the container should
exist offline. The plugin checks both vtables before using it.

Catalogue offsets (same as PC): entries vector `+0x38`, entry size `0x130`, ready byte `+0x5c`.

## Plugin (`replay_drafts=1`, `src/features/profile/replay_drafts.c`)

Client tick, after 10 s in state 13: if the container has no catalogue, calls `user_added(container, &user)` with a
static user whose id is `"orbiskate"`; marks the catalogue ready after 5 s if the posted task never ran. Folder:
`<CatalogVFSRoot>/orbiskate` (`"%s/%s"` at `0x2155241`); CatalogVFSRoot's value on the console is not known.

## Open points

- Whether the PS4 user manager signs a user in offline (the log says "the game already has a media catalogue" then).
- Whether CatalogVFSRoot is writable on the console. Not validated on console.

## Console test 2026-10-19

Both sessions: `replay_drafts: media catalogue 0x… ready, 0 entries` about 25 s after start. The game made the catalogue
for our local user (no "already has" line): the container exists offline as expected. No draft saved during the test:
listing a draft is not checked yet.
