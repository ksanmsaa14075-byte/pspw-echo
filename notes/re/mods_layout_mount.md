# mods — layout bootstrap and content packs (1.29)

Phase 0 of the mods plan: where the PS4 eboot mounts its file systems and loads `layout.toc`,
to find the equivalent of ReSkate `addr::mod_layers::{classify, load_layer, layout_bootstrap}`.

Offsets below are IDA addresses in `tools/ida/eboot_129.i64` (module offset = IDA − 0x400000).
Nothing here is in `src/build/` yet.

## rs_vfs_bootstrap_mounts — 0x7cf1760 (offset 0x78f1760)

- First 16 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec`
- Reads the VFS singleton `qword_CE474C8` (= `ADDR_MEDIA_CATALOG_VFS` 0xca474c8).
- In this order:
  1. `rs_vfs_mount(vfs->fs, qword_CE474D0, "/native_data")` (0x7cf1814)
  2. `rs_vfs_mount(vfs->fs, qword_CE474D8, "/native_root")` (0x7cf1873)
  3. `rs_vfs_mount_download0_dir(vfs, "LCU")` (0x7cf1893)
  4. `rs_vfs_mount_download0_dir(vfs, "content_packs")` (0x7cf18a2)
  5. `rs_layout_bootstrap(vfs, "layout.toc", flag)` (0x7cf190b)
- Strings: `"/native_data"` 0xa77cd2e, `"content_packs"` 0xa77cd4c, `"layout.toc"` 0xa77cd5a.
- PC reference `layout_bootstrap` 0x41bc220 does LCU, Patch, Data. The PS4 split is different:
  mounts first, then a separate layout step. Confidence: `probable`.

## rs_vfs_mount_download0_dir — 0x7cf1310

- Builds `"/download0/" + name`, `sceKernelStat`, creates the directory if missing
  (`sub_4F55440`), then allocates a 120-byte native file system on that path (`sub_8DB6DB0`).
- `/download0/` is the title's download data area: `/user/download/CUSA37423/` from FTP.
- So the game itself creates `/download0/content_packs/`. Confidence: `probable` (decompile truncated
  after the allocation; the mount point name is not proven).

## rs_layout_bootstrap — 0x7cf0ba0

- Called with `"layout.toc"`. Decompiler output broken (stack strings + exceptions); calls the
  layout manager through vtable slots +0x20, +0x158, +0x78, +0x68, +0x30, +0x110, +0x148, and
  mounts `"/fs"` (0x7cf11cc). Not analysed yet. Candidate for the `load_layer` equivalent.
- Other `/native_data/…` users: 0x7cec9b0 (builds `/LCU/x_y`, `/native_data/Patch/x_y`,
  `/fs/x_y` candidate lists), 0x7ceed80 (`/native_data/Data/<platform>/loc/`, localisation).

## Content packs — rs_content_packs_scan_layouts 0x75f1310, rs_content_packs_refresh 0x75f50d0

- `rs_content_packs_scan_layouts` lists `"/content_packs/"` (0xa721b10) for `"*layout.toc"`
  (0xa721960), depth 1, via `sub_8DC7600`.
- Called from `rs_content_packs_refresh`, slot +0x78 of the vtable at 0xc0910b0
  (RELRO entries are stored unrelocated: value + 0x400000 = function). `refresh` diffs the
  found packs against the known set (`sub_75F14E0` set ops), then calls listeners (+0xA0, +0xC0).
- Related: `/persistent/contentpacks/` (0xa528b5c, sub_1F22450), `/contentpacks` (sub_22F9000,
  sub_22F9A80), `"*layout.toc"` + `"frostbite_v1"` in sub_22FA440, `__DingoContentPackHasher`
  (0xa571bb1), `dingo.services.frostbite_assets.data.game.v1.FrostbiteContentPack`,
  `ContentPacksProcessedEvent`.
- Idea: the game natively loads extra layouts from `/download0/content_packs/<pack>/layout.toc`.
  A merged mod layer placed there might mount with no hook. Open questions:
  - is a pack accepted offline, or only when the server lists it (FrostbiteContentPack)?
  - what does `__DingoContentPackHasher` check (integrity against a server manifest?)
  - are TOC envelopes signature-checked on PS4 (PC: `native_patch_support::verifier`)?
- Two separate systems (2026-11-19):
  - **Frostbite content packs** `/content_packs/` (download0). The manager has a primary vtable at
    0xc0910b0 whose `0xc0910e8` neighbour `sub_75EDEF0` names `"ContentBackend"` and
    `"/fs/chunkmanifest"`: it is the install-chunk backend. Secondary vtable (offset-to-top −0x10) at
    0xc091118: `refresh` +0x10, `sub_75F5C00` +0x38 (thunk to `rs_content_packs_scan_layouts`).
    `sub_7C81C20` parses the layout install manifest (`installBundle`, `persistentIndex`,
    `alwaysInstalled`, `mandatoryDLC`, `optionalDLC`, `contentPack`, ...).
  - **Dingo content packs** `/contentpacks`: `sub_1F22450` mounts a `"Redirect"` file system
    (vtable 0xc185fc0) at `/contentpacks` that points to `"/persistent/contentpacks/"`. Fed by the
    online service (`FrostbiteContentPack`, `ContentPackDownloadEvent`), hashed by
    `__DingoContentPackHasher`. Server-driven: not a candidate for offline mods.
- Confidence: `à vérifier`. Next step: probe on console (does `/download0/content_packs/` exist,
  what's in it), then trace the listeners of `refresh`.

## Console probe (run of 9752859, 2026-11-19)

Read in the log (`mods_probe`):
- `/app0/Data/`: `layout.toc`, `chunkmanifest`, `initfs_Gen4b`, `Gen4b/` (no `Patch/` folder in `/app0`: the
  1.29 update is merged into the app image).
- `Gen4b/`: superbundle TOCs `buildkititems`, `customization`, `dingotiermanager`, `globals`, `items`, `ui`;
  `levels/game/<level>/<level>.toc`; `loc/<lang>.toc`; CAS archives only under
  `configurations/layout/{initial,default}installpackage[_<lang>]/` (48 + 25 + 1 per language).
- `/download0/`: `LCU/` and `content_packs/` exist and are empty; also `temp/`, `persistent/`, `Electronic Arts/`.
- `st_size` from `sceKernelStat` on `/app0` is wrong (eboot.bin shows 435200): do not trust it on PFS.
- The first version (44a6755) froze the boot inside `Gen4b/configurations`; the thread now waits 30 s and
  sleeps between reads.

Files pulled from `/data/OrbiSkate/probe/` (not committed, game data): `layout.toc` is a DbObject after the
0x22c envelope `00 d1 ce 01` + 0x100-byte signature: `superBundles[{name}]`, `fs: ['initfs_Gen4b']`,
`head`, `layeredInstallChunkFiles`, `unlayeredInstallChunkFiles`, `installManifest{platform: 'Gen4b', ...}`.

## No TOC signature check on PS4

PC ReSkate hooks `native_patch_support::verifier` (BCryptVerifySignature on the envelope). In eboot 1.29 the
only code comparing against the envelope magic (`cmp reg, 0CED100h` after `and 0xFEFFFFFF`) is:
`0x7c8a500`, `0x7c8a740`, `0x7cec9b0`, `0x7cf68e0`. All four just skip 0x22c bytes (`v10[139]`, i.e.
+556) when the magic matches and keep the whole buffer otherwise. No hash or signature call around them.
So an edited or unsigned TOC (envelope or not) should load with no bypass. Confidence: `probable`
(search by immediate only; to confirm on console with an edited TOC).

## Layout manager — vtable 0xc0cb1f8

- Built in `rs_layout_bootstrap` (lea at 0x7cf0d4d). Slots called there: +0x20 `sub_7CB70A0`,
  +0x30 `sub_7CC7630`, +0x68 `sub_7CC79F0`, +0x78 `sub_7CC7C80`, +0x110 `sub_7CC8D80`,
  +0x148 `sub_7CCA1C0`, +0x158 `sub_7CBDEF0`. A second copy of the table sits 0x9b8 further (0xc0cbbb0).
- `sub_7CC7C80` (+0x78): takes a path (`a3`), looks it up on the fs at `this[40]`, walks the layers of
  `a2` (+104..+112, kind byte at layer+112, looks for kind 3), reads the file through the envelope reader
  `0x7c8a500` (strings `base`, `head`). Candidate for PC `load_layer` (vtable slot 0x60 there).
  Decompile truncated (marked noreturn).
- `sub_7CC8D80` (+0x110): parses a layout: `head`, `installManifest`, `base`, `superBundles`/`name`,
  mounts a `Redirect` to `/native_data/Data/`, special-cases `globals`.
- initfs loader `sub_7CEC9B0` (callers `sub_84E9140`, `sub_84EB2F0`): tries `/LCU/<x>_<y>`, then
  `/native_data/Patch/<x>_<y>`, then `/fs/<x>_<y>`; handles `$file`, `payload`, `inheritContent`,
  `deletedContent`, `encrypted`. So `/LCU` (= `/download0/LCU`, writable over FTP) has priority over Patch
  for initfs.
- Confidence: `à vérifier`.

## Layout layers: /LCU > Patch > Data (2026-11-19)

- `sub_7CB70A0` (slot +0x20) builds the layer path set: +16 `"/native_data/Data/"` (kind 0),
  +40 `"/native_data/Patch/"` (kind 2), +64 `"/LCU/"` (kind 3). Strings are stack-built from
  `xmmword_A77C5E6` / `xmmword_A77C5F9`; `"/LCU/"` is a literal.
- `sub_7D09180(mgr, set, kind, out)` = prefix of `kind` + file name.
- `rs_layout_bootstrap`, after +0x158: for `"layout.toc"`
  1. kind 3: if `/LCU/layout.toc` exists (`sub_8DC4E30`), call +0x78 `sub_7CC7C80` (0x7cf1016);
  2. kind 2: if `/native_data/Patch/layout.toc` exists, call +0x68 `sub_7CC79F0` (0x7cf10e4);
  3. kind 0: always +0x68 on `/native_data/Data/layout.toc` (0x7cf114b);
  then +0x30, +0x110 (parse), `sub_7CF0060`, +0x148.
- `sub_7CC79F0` and `sub_7CC7C80` both create a layer through `sub_7C89790(mgr, name, path, kind)`
  (kind in ecx: 3 for LCU, from `sub_7C89550` for the other one).
- So the game natively stacks a layout from `/LCU/` (= `/download0/LCU`, FTP
  `/user/download/CUSA37423/LCU/`) on top of Data: the slot ReSkate fills with its `.reskate` patch layer on
  PC (via `classify`/`load_layer` hooks). If it works, no hook is needed to mount a mod layer.
- Risk: the LCU service may wipe the folder. `sub_75F8AB0` calls `sub_8DC5F80(vfs, "/LCU", 1, 0)`
  (recursive delete, probable); callers `sub_75F62F0`, `sub_75F8870` (boot monitor,
  `/LCU/bootMonitor.dat`), `sub_75F8BF0`, `sub_75F8E70`, `sub_75F9340`, `sub_75F9AE0`. Unknown whether
  the LCU service runs offline: to see on console.
- Confidence: `à vérifier`.

## LCU service keeps or wipes /LCU (console run of 7bb4773, 2026-11-19)

Read in the log (`trace_export` with `/LCU/`): with an unchanged copy of Data `layout.toc` staged in
`/download0/LCU/`, the game opens it 5 times at +6.58 s, writes `/LCU/bootMonitor.dat` (24 bytes), then
unlinks `/LCU/layout.toc` and `/LCU/bootMonitor.dat`, and re-opens `/LCU/layout.toc` (ENOENT). The boot then
goes on with Data only.

IDA (LCU service state machine `sub_75F62F0`, case 2):
- `sub_75FA030(kind, out, want_head)` reads the layout of layer `kind` (path from `sub_7D09180`, envelope
  reader `0x7c8a740`) and stores `head` (want_head=1) or `base` (0) big-endian in `out`.
- +0xE0 = Patch head, else Data head (game head; Data `layout.toc` head = 599081, no `base`);
  +0xE4 = LCU head (`sub_75F78B0`); +0xE8 = LCU base (`sub_75F7A20`); +0xEC from `/LCU/lcumanifest.dat`.
- `this+83 = boot_monitor_ok && game_head == lcu_base && lcu_head > game_head`;
  `if (lcu_head != 0 && game_head != lcu_base) sub_75F8AB0(this)` = recursive delete of `/LCU`.
- So an LCU layer must carry `base` = game head and `head` > game head. The test copy had no `base`.
- `sub_75F9AE0` (boot monitor) also wipes after repeated failed boots (counters in `bootMonitor.dat`).
- Confidence: `probable`.

Console run with `head: 599082`, `base: 599081` (2026-11-19), read in the log: `/LCU/layout.toc` opened, no
unlink, `bootMonitor.dat` written then re-read, then the game opens `/LCU/initfs_Gen4b` (ENOENT, falls back)
and reads `/LCU/layout.toc` again. The file was still there at +30 s (14665 bytes). The boot completes.
So the base/head rule holds: the LCU layer is kept and taken into the layout. Confidence: `validé console`
for "the LCU layer is kept"; whether its superbundles override Data is not tested yet.

Console run of 4162515 (2026-11-19), read in the log: with an unmodified `Gen4b/ui.toc` staged in the LCU layer,
the game opens `/download0/LCU/Gen4b/ui.toc` at boot (right after `/app0/Data/chunkmanifest`) and runs on.
Superbundle TOCs are looked up in the LCU layer. Next test: LCU `Gen4b/globals.toc` with the chunk-table
indices of the Grom and San Vanzelo load screens swapped (chunks f8d8be7f… and b3393d75…, archive 49).

Console runs of 4162515/d02c37c (2026-11-19/20), reported by the user:
- LCU = layout + `Gen4b/ui.toc` + `Gen4b/globals.toc` (Grom/San Vanzelo load-screen chunks swapped): loading San
  Vanzelo shows the Grom picture. **A TOC in the LCU layer overrides Data in game** (`validé console`).
- Same run, in the world: the local skater is invisible.
- LCU = layout + `ui.toc` only: still invisible. LCU empty (staging folder removed): visible.
- So an active LCU layer (copy of Data layout with base/head set) hides the skater; not the swapped chunks.
  Cause unknown; next split: layout only.
- LCU = layout only (head 599082, base 599081): still invisible, and no other `/LCU/` open in the trace. So the
  "active" state itself hides the skater.
- `this+83` is read by the getter `0x75F80A0` (vtable `0xC091910` slot 11, `+0x58`; callers not found yet).
  `sub_84EB2F0` reacts to the LCU layer mount (layer kind 3): it reads `initfs` from the layer and loads
  `/data/SharedTypeDescriptors_LCU.ebx`.
- In the trace the layer is mounted and its TOCs opened before the LCU service checks head/base. Next test:
  head = base = game head (no wipe, `this+83` stays 0) with the swapped `globals.toc`.

## Chunk tables and the move to a Patch layer (2026-11-20)

Console runs of b51f8f4, read in the log (`vfs_file_exists` trace, notes/re/mods_vfs_exists.md):
- LCU layout with empty `layeredInstallChunkFiles`/`unlayeredInstallChunkFiles`: the game tests only `cas.cat` of each
  install package in `/LCU/` (no `cas_XX.cas`), finds `/LCU/Gen4b/globals.toc`, then freezes on the splash (~5 s, no
  file open traced). So a layer needs the chunk tables (ReSkate keeps Data's full tables in its patch too).
- Full tables (head = base = game head): per package the game tests `/LCU/.../cas.cat` and `cas_01.cas` (both absent)
  then falls through to Data (`sub_7CB81A0`: first layer holding the install chunk). Superbundles absent from LCU
  (`ui`, `items`, `customization`, `buildkititems`, levels, `loc/*`) are tested and fall through too. The swapped
  `globals.toc` is used (San Vanzelo text with the Grom picture). Skater still invisible.
- ReSkate never uses the LCU slot: it mounts its merged patch as kind 2 (Patch). The PS4 Patch prefix is moved to
  `/LCU/Patch/` (notes/re/mods_layer_prefix.md); the staging goes to `/download0/LCU/Patch/`, `/download0/LCU`
  holds nothing else. To test: skater visible with a Patch layer.

Console run of 2a22d30 (2026-11-20). Read in the log: `Patch prefix '/native_data/Patch/' -> '/LCU/Patch/'`, then
`exists '/LCU/Patch/layout.toc' -> 1`, with no LCU layer (`/LCU/layout.toc` is absent). The install-package archives
are tested in `/LCU/Patch/` and fall through to Data. Reported by the user: loading San Vanzelo shows the Grom
picture (the swapped `globals.toc` of the Patch layer is used), and **the skater is visible**. So a Patch layer
(kind 2) overrides Data without the LCU side effect (`validé console`). Limit: the staging copy runs at +30 s, so
a change is only read on the next boot.
