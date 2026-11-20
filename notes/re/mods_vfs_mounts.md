# mods — VFS mount table and real-path backends (1.29)

Question: can the game's VFS read a mod layer straight from the real `/data/OrbiSkate/mods/patch/` instead of a copy
in `/download0/LCU/Patch/`? Answer: **yes**. The VFS is a tree of mount points; each mount is a backend object, and
the native backend (`sceKernel*` on a real root path) can be built on any real path, `/data/...` included. The engine
itself mounts the real `/data` (as `/sony_data`), but only after the layout bootstrap, so a plugin mount is needed.

IDA addresses (offset = IDA − 0x400000). Renamed in IDA: `rs_native_fs_ctor`, `rs_vfs_resolve`,
`rs_vfs_resolve_mount`, `rs_vfs_create_singleton`, `rs_vfs_engine_mounts`, `rs_native_fs_open`, `rs_native_fs_stat`,
`rs_native_fs_opendir`.

## VFS objects

- Singleton `qword_CE474C8` (= `ADDR_MEDIA_CATALOG_VFS`), built by `rs_vfs_create_singleton` `0x8DB6CD0`:
  `sub_8DC4110(obj, "/data", alloc)` (24 bytes; `"/data"` is the default dir for relative paths, read at `a2+48` in
  `rs_vfs_resolve`), then two native backends on `sub_8DB6B20()` = real `"/app0/"` (or `"/hostapp/"` on a devkit):
  `qword_CE474D0` (mounted later as `/native_data`) and `qword_CE474D8` (`/native_root`).
- File system `fs = *(vfs+16)`: `fs+0` = `ScePthreadMutex` (locked by `sub_50E2610(fs, &timeout)` = timed lock then
  `++*(int*)(fs+8)`; released by `--*(int*)(fs+8); scePthreadMutexUnlock(fs)`), `fs+16` = lock retry count,
  `fs+40` = root node, `fs+72` = set of mounted backends.
- Node: `+0` = backend (refcounted, 0 = no mount), `+8..+16` = children vector (32-byte entries: 16-byte engine
  string name, `+24` = child node), `+40` = flags.
- Backend: `+0` vtable, `+8` refcount (dword), `+12` flags (bit 0 = `\` separator, bit 0x40 = add separator after
  the prefix), `+16` engine string = real root prefix.

## Path resolution

- `rs_vfs_resolve` `0x8DC3740(out, fs, path, a4, a5)` (first 32 bytes
  `554889e5 41574156 41554154 534881ec 68020000 488b05d5 22480389 8d94fdff`): copies `path` (relative paths get the
  default dir), splits it (`sub_8DBBB60`), locks `fs`, calls `rs_vfs_resolve_mount`, unlocks. Out: `+0` backend,
  `+552` real path string, `+1280` ok byte, `+1288` `{char *path, u32 len, u64 extra}` view handed to the backend.
- `rs_vfs_resolve_mount` `0x8DBCEB0`: walks the tree from `fs+40` matching each component case-insensitively
  (table `0xC5F9540`); keeps the **deepest node whose backend is non-null**, then writes `backend+16` (real prefix)
  + the remaining components joined with `/`. So mounts nest: a mount at `/a/b` wins over `/a` for `/a/b/...`.
- `vfs_file_exists` `0x8DC4E30` (notes/re/mods_vfs_exists.md): backend non-null → `backend->vtable[+0x28](backend,
  &view, stat_out)`; else `sub_8DBD6D0` (is the path a virtual directory node of the tree). Open (`0x8DC47A0`),
  mkdir (`0x8DC5010`), list (`0x8DC6340`), recursive delete (`0x8DC5F80`) take the same path through
  `rs_vfs_resolve` and the backend vtable.

## Mount API

- `rs_vfs_mount` `0x8DBD8C0` (offset `0x89BD8C0`), `bool rs_vfs_mount(fs, backend, const char *vfs_path)`.
  First 32 bytes: `554889e5 41574156 41554154 534881ec f8000000 488b0555 81480348 89b5e8fe`.
  Splits `vfs_path`, walks the tree, **creates missing child nodes** (`sub_8DC0640(node, name, len, fs+32)`), stores
  `backend` in the last node (refcount +1; an older backend there is released and `sub_8DBCC50(fs, old, 1)` called),
  adds it to the set at `fs+72` (`sub_8DC2920`). Every caller holds the `fs` lock around it.
- `rs_native_fs_ctor` `0x8DB6DB0` (offset `0x89B6DB0`), `void ctor(void *this /*120 bytes*/, const char *real_root)`.
  First 32 bytes: `554889e5 41574156 41554154 534881ec b8000000 488b0565 ec480349 89fe4889`.
  Copies the root, turns `\` into `/`, adds a trailing `/`, sets `+8` = `0x84_00000000` (refcount 0, flags 0x84),
  root string at `+16` (inline buffer `+0x30`), `"Sony"` at `+0x70`, vtable `0xC185AF0`; initialises AIO once
  (global `byte_CE47500`); special case only for paths containing `dev_bdvd`. Nothing restricts the root to
  `/app0` or `/download0`.
- Allocation: `rs_allocate` `0x16D5520(*(void **)0xC8BBEC0, 120, 16, *(int *)0xC8B67E4)` (first 32 bytes
  `554889e5 41574156 41554154 534883ec 284989d6 488b15f5 04b70a48 89f3488b`). Every native mount uses this exact call.
- Pattern of all game mounts (ex. `rs_vfs_mount_download0_dir` `0x7CF1310`, 0x7cf1463..0x7cf167b):
  ```
  obj = rs_allocate(qword_C8BBEC0, 120, 16, dword_C8B67E4);
  rs_native_fs_ctor(obj, "/download0/LCU");
  lock(fs = *(vfs+16)); rs_vfs_mount(fs, obj, "/LCU"); unlock(fs);
  ```

## Mount table (callers of `rs_vfs_mount`)

| VFS root | backend | real target | where |
|---|---|---|---|
| `/native_data` | native `qword_CE474D0` | `/app0/` | `rs_vfs_bootstrap_mounts` 0x7cf1814 |
| `/native_root` | native `qword_CE474D8` | `/app0/` | 0x7cf1873 |
| `/LCU` | native | `/download0/LCU/` | `rs_vfs_mount_download0_dir` 0x7cf166a (call 0x7cf1893) |
| `/content_packs` | native | `/download0/content_packs/` | same (call 0x7cf18a2) |
| `/fs` | layout manager +0x148 result | install-chunk fs | `rs_layout_bootstrap` 0x7cf11da |
| (dynamic) | native | per entry | `sub_7CF0060` 0x7cf0478, only when `qword_CD7EDB8 != 0` (dev path) |
| `/sony_data` | native | **real `/data/`** (or `/devlog/app/`) | `rs_vfs_engine_mounts` 0x84e8e43 |
| `/data` | `"Memory"` fs (vtable `0xC185F40`, 0x88 bytes) | in-memory | 0x84e9084 |
| `/temp`, `/screenshots` | `"Redirect"` fs (vtable `0xC185FC0`) | VFS path `/temp/...` | `sub_84E9230` 0x84e9377 / 0x84e9487 |
| `/crash_dumps` | native | `/data/crash_dumps` | 0x84e9524 |
| `/scratch` | native | `sceAppContentTemporaryDataMount2` point | `sub_3657B70` 0x3657c33 |
| `/persistent` | native | (download0 `persistent/`) | `sub_3657C70` 0x36581a3 |
| `/contentpacks` | `"Redirect"` | `/persistent/contentpacks/` | `sub_1F22450` 0x1f22f9a |
| `/replay` | native | stack-built path | `sub_88CC390` 0x88cd4fa |

- So the VFS `/data` (`/data/SharedTypeDescriptors.ebx`, `/data/Scripts/...`) is an **in-memory** fs, not the real
  `/data`. The real `/data` is `/sony_data`.
- Order (`rs_vfs_engine_mounts` `0x84E8CF0`, a vtable method, no direct xref): `rs_vfs_bootstrap_mounts`
  (0x84e8d69) → which mounts `/native_data`, `/native_root`, `/LCU`, `/content_packs` and then calls
  `rs_layout_bootstrap` (0x7cf190b) → then back in `rs_vfs_engine_mounts`: `/sony_data` (0x84e8e43), `/data`
  (0x84e9084). **`/sony_data` does not exist yet when the layouts are read**, so `"/sony_data/..."` cannot be the
  Patch prefix.
- Confidence: `sûr` for the table and order (disassembly), `probable` for the backends' runtime behaviour.

## Native backend vtable `0xC185AF0` (RELRO, value + 0x400000)

Every slot gets the already resolved real path as `view->path` (`*a2`/`*a3`) and calls libkernel on it directly:

| slot | function | does |
|---|---|---|
| +0x10 | `sub_8DB78A0` | stat (+0x28), then `sceKernelRmdir`/`sceKernelUnlink` |
| +0x18 | `sub_8DB7530` | rename (fails if the target exists, unless asked) |
| +0x20 | `sub_8DB75A0` | `sceKernelRename` |
| +0x28 | `rs_native_fs_stat` `0x8DB7910` | `sceKernelStat` → times, size, dir/readonly bits (= exists) |
| +0x30 | `sub_8DB79E0` | `sceKernelUtimes` / `Chmod` / `Truncate` |
| +0x38 | `rs_native_fs_opendir` `0x8DB7AF0` | `sceKernelOpen(path, O_DIRECTORY)` + `Fstat`, dir iterator (vtable `0xC186240`) |
| +0x48 | `sub_8DB7870` | `sceKernelMkdir(path, 0777)` |
| +0x68 | `rs_native_fs_open` `0x8DB75C0` | `sceKernelOpen` (flags from mode), `Fstat`, file object (vtable `0xBD0B7B8`) |

First 32 bytes:
- `0x8DB75C0` (offset `0x89B75C0`): `554889e5 41574156 41554154 534881ec 98000000 4c8b2d55 e4480349 89d489f3`
- `0x8DB7910` (offset `0x89B7910`): `554889e5 41565348 81ec8000 00004c8b 350be148 03c5f857 c04889d3 498b0648`
- `0x8DB7AF0` (offset `0x89B7AF0`): `554889e5 41574156 41554154 534881ec 98000000 4c8b2525 df480349 89f6baff`
- `0x8DB7870`: `554889e5 488b3ebe ff010000 e8af9968 0185c00f 94c13d11 0002800f 94c008c8`
- `0x8DB78A0`: `554889e5 41565348 83ec304c 8b357ee1 4803488d 55c84889 f3498b06 488945e8`
- `0x8DB7530`: `554889e5 41574156 534883ec 284c8b3d ece44803 4889d349 89f685c9 498b0748`
- `0x8DB75A0`: `554889e5 488b3e48 8b32e8a1 9c680185 c00f99c0 5dc39090 90909090 90909090`
- `0x8DB79E0`: `554889e5 41574156 41554154 534883ec 284c8b2d 38e04803 4189cf48 89d34989`

These slots serve **every** native mount (`/app0` data included): a real-path redirect there is a hot path.
The open trace that showed `/download0/LCU/Gen4b/ui.toc` confirms opens reach libkernel with the real path.

## Options

1. **Own mount (recommended).** In the existing kind-2 hook of `sub_7D09180` (game thread, inside
   `rs_layout_bootstrap` at 0x7cf10b4, after `/LCU` and `/content_packs` are mounted, before the Patch
   `vfs_file_exists` at 0x7cf10c7; no `fs` lock held there: the only locks in `rs_layout_bootstrap` are at
   0x7cf11ab for `/fs`), once:
   ```
   fs = *(void **)(*(void **)ADDR_VFS + 16);
   obj = rs_allocate(*(void **)0xC8BBEC0, 120, 16, *(int *)0xC8B67E4);
   rs_native_fs_ctor(obj, "/data/OrbiSkate/mods");
   scePthreadMutexLock(fs); ++*(int *)(fs + 8);
   rs_vfs_mount(fs, obj, "/mods");
   --*(int *)(fs + 8); scePthreadMutexUnlock(fs);
   ```
   and write `"/mods/patch/"` (12 chars, fits the inline engine string) instead of `"/LCU/Patch/"` in set+40.
   `/mods/patch/layout.toc` → real `/data/OrbiSkate/mods/patch/layout.toc`. `classify` (`sub_7C89550`) case-folds,
   second element `patch` → kind 2. The real path keeps the prefix's case: lowercase `patch` matches the folder.
   `/mods` is not used by the game (no such string in the eboot). No new hook: three game calls + two globals.
   Keeps mods out of `/LCU`, which the LCU service and its boot monitor may wipe (`sub_75F8AB0` →
   `sub_8DC5F80(vfs, "/LCU", 1, 0)`).
   - Variant: nested mount `/LCU/Patch` → `/data/OrbiSkate/mods/patch` (deepest mount wins) keeps the current prefix,
     but a recursive delete of `/LCU` might walk into it: avoid.
   - Not possible: prefix `"/sony_data/..."` (mounted after the layout bootstrap, and its second element is not
     `patch`).
2. **Real-path redirect** `/download0/LCU/Patch/` → `/data/OrbiSkate/mods/patch/` in the native backend: hooks on
   +0x68 open `0x8DB75C0`, +0x28 stat `0x8DB7910`, +0x38 opendir `0x8DB7AF0` at least (and +0x48 mkdir, +0x10
   delete, +0x18/+0x20 rename, +0x30 setattr for full coverage). Each must swap `view->path` and `view->len`
   with a rebuilt string. Seven hot hooks for every file of the game: not worth it.
3. Keep the copy: works (`validé console`, 2a22d30) but costs the full copy and only applies on the next boot.

Confidence: `validé console` for the `/mods` mount (commit `4738c50`, 2026-11-20): log `VFS /mods -> /data/OrbiSkate/mods: mounted`, `exists '/mods/patch/layout.toc' -> 1`, the swapped load screen from `/data/OrbiSkate/mods/patch/Gen4b/globals.toc` shows in game, skater visible.
