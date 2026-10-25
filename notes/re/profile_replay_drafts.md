# Replay drafts: media catalogue (1.29) — confidence `probable`

- Reference: `Extension/Settings/replay_drafts.cpp`, `Engine/Game/Build/20260929/media_catalog.h`.
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`). PC: `Skate.exe`, objdump.

## Found

| Role | PC RVA | PS4 IDA | `addr.h` | First 32 bytes (PS4) | Evidence |
|---|---|---|---|---|---|
| `lookup(services)` | `0x90c420` | `0x26faf10` `rs_media_catalog_lookup` | `0x22faf10` | `554889e5 41574156 41554154 534883ec 284c8b25 08abb409 4889fb4c 8db79004` | builds the `"catalog"` key (length 7) and binary-searches services `+0x468/+0x470` (32-byte entries, value at `+0x10`) under the mutex at `+0x490`, as PC (`+0x470/+0x478`, `+0x490`). 23 callers read `result+0x68` (catalogue) and `+0x70` (its control block). |
| `user_added(container, &user)` | `0x651bb0` | `0x2154c30` `rs_media_catalog_user_added` | `0x1d54c30` | `554889e5 41574156 41554154 534881ec a8040000 488b05e5 0d0f0a49 89fe4889` | target of the thunk `0x21577f0` (`this - 0x60`), first entry of the vtable of the subobject at container `+0x60` (`0xbd90288`), as PC's listener vtable `[0]`. Reads `[rsi]` = user, then only the engine string at user `+0x18` (`rbx` reused afterwards). Allocates the 0x60-byte catalogue, stores it at container `+0x68` (`0x2157748`) and its control block at `+0x70`. |
| catalogue first-load task | `0x659980` | `0x218b890` `rs_media_catalog_load_done` | — | — | same body: max of the first dword of each 0x130-byte entry, `+0x58` = max + 1, `byte [+0x5c] = 1`. |
| VFS object (BSS pointer) | — | `0xCE474C8` | `0xca474c8` `ADDR_MEDIA_CATALOG_VFS` | — | the singleton every catalogue file operation goes through: read by `user_added` (`0x215514d`), the save job (`0x218dc7a`), `sub_8DC47A0` open/create, `sub_8DC4E30`, `sub_8DC5F80` recursive delete, `sub_8DC6340` list. Written once at engine init, so scan for it before use. |
| VFS mkdir | — | `0x8DC5010` | `0x89c5010` `media_catalog_vfs_mkdir` | `554889e5 41574156 41554154 534881ec 28050000 4c8b2505 0a480349 89f74889` | `mkdir(vfs, path)`: pushes the path onto the VFS's pending path, then calls the back end's `+0x48` vtable slot (`0x8dbfc3c call qword ptr [rax+48h]`) with `sceKernelMkdir(path, 511)` behind it (`0x8DB7870`). **Nonzero = success** — the save job's `test al,al / jz 0x218dd17` skips all its work when it is zero. It creates one level only, never a parent. |
| save job | — | `0x218DA30` (called from `0x214D810`) | — | — | `v3 = *job` is the manager; `v3[7]` (`manager+0x38`, an engine string) is the folder. Builds `"%s/%u"` (folder, next id) at `0x218dc64`, calls the VFS mkdir at `0x218dc81`, and on zero jumps to `0x218dd17` — no copy, no manifest, no log line, the save simply fails. On success: `sub_21578E0` copies the files, `sub_2158210` writes `<folder>/<id>/manifest.json` (same `"%s/%s"` / `"manifest.json"` pair as `user_added`). |
| catalogue → manager | — | `catalogue+0x30` | — | — | `sub_214C6E0` (save entry) takes `*(catalogue+0x30)` and hands it to `sub_214D810`, the job runner; that is the object whose `+0x38` the save job formats into its path. **Unproven**: on console the read through `catalogue+0x30 → +0x38` produced garbage (`'\xef\xbf\xbd...'`), so `+0x28/+0x30` are probably a `shared_ptr {control, object}` pair; the folder the save job formats has to be read from the job itself, not guessed. |
| catalogue next id | — | `catalogue+0x58` | — | — | `sub_2150400` (entry removal) recomputes it as max(first dword of each entry) + 1, or 1 when the vector is empty; the load task sets it the same way. It only moves when a save or a duplicate reaches the catalogue. |

Container (`add_container` on PC, `0x279720`) is **inlined** in the backend services constructor `0x3135730` (writes
`ADDR_BACKEND_SERVICES_VTABLE`): control block `{vtable 0xbe45de8, refcounts 1/1}`, object at `+0x10` with vtables
`0xbd90200` (object, `ADDR_MEDIA_CATALOG_CONTAINER_VTABLE` `0xb990200`), `0xbd90258` (`+0x58`) and `0xbd90288` (`+0x60`,
`ADDR_MEDIA_CATALOG_LISTENER_VTABLE` `0xb990288`), then subscribed to `"user_manager"` (`sub_6855C0`). Every path of the
constructor reaches this block (flow graph walked back 8 levels, no branch skips it): unlike PC, the container should
exist offline. The plugin checks both vtables before using it.

Catalogue offsets (same as PC): entries vector `+0x38`, entry size `0x130`, ready byte `+0x5c`, next id `+0x58`, the job
manager pointer at `+0x30` (its `+0x38` was expected to hold the folder engine string, but the console read gave garbage —
see the row above).

## Plugin (`replay_drafts=1`, `src/features/profile/replay_drafts.c`)

Client tick, after 10 s in state 13: if the container has no catalogue, calls `user_added(container, &user)` with a
static user whose id is `"orbiskate"`; marks the catalogue ready after 5 s if the posted task never ran. Folder:
`<CatalogVFSRoot>/orbiskate` (`"%s/%s"` at `0x2155241`).

Diagnostics for the save failure (all guarded by `readable`, they cannot fault): it prints the catalogue folder engine
string, `ADDR_MEDIA_CATALOG_VFS`, the resolved mkdir function and the folder the save jobs actually use, then walks the
catalogue folder through the game's own `mkdir` level by level (`mkdir '%s' -> 0x%x`, `FAILED` when zero) so the missing
level, if any, is named. Once the catalogue is ready it also logs `+0x58` changes, which only happen when a save or a
duplicate reaches the catalogue — that separates "the save never got there" from "it got there and failed".

When the entry count grows, the entries just added are dumped (at most 6 per session; a bulk load dumps only its last
two): first the printable runs of the 0x130-byte entry (`entry +0x021 text '...'`), then 32 bytes of hex per line. The
runs are the manifest fields — name, `uriCode`, MIME type, media path — and the hex shows the ids. That is what the native
export's own catalogue entry looks like (its media path is the file `trace_export` then follows).

## Open points

- Whether the PS4 user manager signs a user in offline (the log says "the game already has a media catalogue" then).
- Whether CatalogVFSRoot is writable on the console: the folder is now printed and probed on every run, not yet seen.
- Whether the manager's folder (`+0x38`) equals the catalogue's: if it does not, the save writes outside the folder the
  catalogue lists.
- **2026-10-25**: the entry appears (`media catalogue 0 -> 1 entries`, `entry id 1 -> 2`) but no `<id>/` folder is made
  under `/persistent/catalog/orbiskate` (FTP: empty), and `/scratch/temp_saved_content/` is empty too. The save job's
  mkdir therefore fails or writes elsewhere; the VFS mkdir hook (`hook_replay_drafts`, site `media_catalog_vfs_mkdir`)
  now logs the exact `(path, result)` of every catalogue mkdir, which settles both questions on the next save.
- **2026-10-25, run 2**: the hook never installed on the console: `unexpected displaced size 20 (want 18), restoring`.
  The prologue array held 18 bytes and cut `sub rsp, 0x528` (7 bytes) in half; Detour needs whole instructions, and
  `0x8DC5010`'s prologue is 20 bytes. Fixed to 20 (the bytes are exactly the site's first 20 in `addr.h`), so the
  mkdir lines, which had been coming from our own `make_path`, now also cover the game's own save-job mkdir.
  `/persistent/catalog/orbiskate` itself exists (FTP: `/mnt/sandbox/CUSA37423_000/download0/persistent/catalog/orbiskate`)
  and is empty: level by level `mkdir` answered 1 (made) for all three levels, so writing works and only the
  `<id>` step is in question.

## Console run 2026-10-25 with `trace_export=1` (the native export's own entry)

The file trace (see `replay_video_export.md`) watched a full export from the replay editor. Result: **the catalogue entry
is a thumbnail-only draft**; the game writes no video file at all.

- The export wrote `/temp0/temp_saved_content/screenshot_2026_10_25_15_30_05Z_4c388b85529d7cae5be4bc94_000.png`
  (3 603 965 bytes in 55 writes), copied it to `/download0/persistent/catalog/orbiskate/3/source.png` (220 writes) and
  wrote `/download0/persistent/catalog/orbiskate/3/manifest.json` (548 bytes, one write).
- `manifest.json` fetched over FTP: `schemaVersion 2`, empty `uploadId`/`name`/`uriCode`, `files` = only `source.png`,
  `context {cid "", v_dur_i 120, rndr_dur_i 120, vis {filter_s "None", frame_s "None"}}`,
  `metadata {UserLocation "", additionalTag "02:00"}`. It describes a 2-minute video draft whose only local file is the
  thumbnail.
- At +184 549 ms the game unlinked `source.png` and `manifest.json` and the catalogue went from 2 to 1 entries: the
  failed export's entry was removed again. The entry dump taken while it existed showed only pointers and empty fields,
  consistent with the manifest.
- The `media_catalog_vfs_mkdir` hook now runs (the 20-byte prologue fix) and prints the caller address, so the code path
  that creates the `<id>` folder is identifiable in the next log.

## Console test 2026-10-19

Both sessions: `replay_drafts: media catalogue 0x… ready, 0 entries` about 25 s after start. The game made the catalogue
for our local user (no "already has" line): the container exists offline as expected. No draft saved during the test:
listing a draft is not checked yet.
