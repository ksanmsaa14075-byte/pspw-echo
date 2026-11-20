# mods — VFS file-exists test (`vfs_file_exists`)

- IDA `0x8DC4E30` (`sub_8DC4E30`), offset `0x89c4e30`. Confidence: **probable**.
- First 32 bytes: `554889e5 41574156 41554154 534881ec 48050000 4c8b25e5 0b480348 89f24989`.
- Signature: `bool exists(vfs, const char *path)`. Resolves `path` through `sub_8DC3740(vfs+16, path, 1, 0)`, then asks
  the mounted backend (vtable `+40`) or `sub_8DBD6D0`. Returns a byte, nonzero = present. Same shape as the VFS mkdir
  `0x8DC5010` (`media_catalog_vfs_mkdir`, notes/re/profile_replay_drafts.md): 20-byte prologue ending in `sub rsp,0x548`.
- 46 callers. The layer code calls it from `sub_7C8A8D0` (`0x7c8a970`). That loop builds each candidate path of an
  install chunk's files in one layer (vtables `0xC0CAF80` / `0xC0CAFA8`, slot 2 `sub_7C8B130` / `sub_7C8B500`) and
  stops at the first that exists.
- `sub_7CB81A0` walks the layers (`a2+104..112`, layer kind at `+112`, index at `+116`) and uses it to find the layer
  holding a chunk's archives. Per layer, the archives come from `layeredInstallChunkFiles` (`sub_7CBC230`, records of
  8 bytes: u16 archive, u32 install chunk id, stored per layer index in the map at `this+464`, looked up by
  `sub_7CBBD80`) or `unlayeredInstallChunkFiles` (`sub_7CBC6C0`).
- Why it matters: these tests never open the file, so the `/LCU/` open trace cannot show them. Hooked observe-only
  (`hook_mods_layer_trace`, config `mods_layer`) to log every path under LCU and its answer.
