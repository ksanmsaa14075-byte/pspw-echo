# mods — layer prefix by kind (`layout_layer_prefix`) and Patch classify

- IDA `0x7D09180` (`sub_7D09180`), offset `0x7909180`. Confidence: **validé console** (2a22d30, 2026-11-20: Patch layer read from `/LCU/Patch/`).
- First 32 bytes: `554889e5 41574156 41554154 53504889 cb4989fe 83fa030f 845e0100 0083fa02`.
- `u64 sub_7D09180(manager, set, int kind, out_string)`: appends the prefix of `kind` from the path set
  (`kind 0` = set+16 `/native_data/Data/`, `2` = set+40 `/native_data/Patch/`, `3` = set+64 `/LCU/`; any other kind adds
  no prefix), then the file name at manager+168, to `out`. Engine string: 16 bytes, inline when bit 7 of byte 15
  is clear (length `15 - byte15`), else heap pointer at +0 and length at +8.
- 6 callers: `rs_layout_bootstrap` (`0x7cf0fe6` LCU, `0x7cf10b4` Patch, `0x7cf1132` Data, each `layout.toc`),
  the LCU service `sub_75F62F0` (`0x75f74fc`) and its layout reader `sub_75FA030` (`0x75fa0b0`), `sub_7CCA3B0`.
- The set is built by the layout manager slot +0x20 `sub_7CB70A0` (notes/re/mods_layout_mount.md).

## classify (`sub_7C89550`)

- `u8 classify(const char *path)`: copies the path, splits it on `\` and `/` (`sub_16EA490`, up to 16 parts) and
  returns **2** when the second element is `patch` (case folded through the table at `0xC5F9540`), else **0**.
  Called by the Patch/Data loader (layout manager +0x68, `sub_7CC79F0`, `0x7cc7b72`) before
  `sub_7C89790(manager, name, path, kind)`. The LCU loader (+0x78) passes kind 3 itself.
- Same role as ReSkate `addr::mod_layers::classify` (PC `0x41ded80`), which ReSkate hooks to give its mod folder the
  Patch kind. On PS4, `/LCU/Patch/layout.toc` already classifies as 2 (second element `Patch`): no classify hook.

## Use

- `hook_mods_layer_prefix` (src/features/mods/layer.c, config `mods_layer`) rewrites set+40 from the exact stock
  `/native_data/Patch/` to inline `/LCU/Patch/` on the first kind-2 call. `rs_layout_bootstrap` then finds
  `/LCU/Patch/layout.toc` and loads it through +0x68 as a Patch layer (kind 2), the slot ReSkate uses on PC.
- Why: an LCU layer (kind 3) hides the local skater even with an unchanged copy of the Data layout
  (notes/re/mods_layout_mount.md); the engine treats kind 3 apart (`sub_84EB2F0`: initfs and
  `SharedTypeDescriptors_LCU.ebx`; `sub_7CB81A0` skips kind 2/3 layers on its flag; boot monitor, `lcumanifest.dat`).
- The same hook syncs `/data/OrbiSkate/mods/patch/` into `/download0/LCU/Patch/` on its first kind-2 call (game thread,
  `rs_layout_bootstrap` at `0x7cf10b4`, right before the `Patch/layout.toc` test): copies only missing, resized or
  newer files, removes what the source lost, and empties the rest of `/download0/LCU`. A change is read on that boot.
- Since then the hook first tries to mount `/data/OrbiSkate/mods` as the VFS root `/mods`
  (`notes/re/mods_vfs_mounts.md`) and moves the prefix to `/mods/patch/`: no copy. The `/LCU/Patch/` copy is the
  fallback when the mount fails (log `mods layer: VFS /mods -> …`). Mount `validé console` (commit `4738c50`).
