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
