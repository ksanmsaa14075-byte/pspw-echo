# Build identity (PS4 game files)

Local copy of the game: `game/` (git-ignored). `Base/Image0` is the base game, `Update/Image0` is the update.

## Version: 01.25

- The update is **01.25**, confirmed by the user.
- `game/Update/Image0/sce_sys/param.sfo` is **byte-identical** to the base one (`APP_VER 01.00`, `VERSION 01.23`,
  `CATEGORY gd`, SHA-256 `48c9e2128d8834eb7dbd6c7dfa0f78762d2d2adf9d5856ced653f0fca6ce3fad`). It is a copy made by the
  image, not the update's own `param.sfo`. Do not use it to identify the version.
- Title ID `CUSA37423`, Content ID `UP0006-CUSA37423_00-SKATEPS4GAME0000`.

## eboot used for reverse engineering

`input/eboot.bin` (the file loaded in Ghidra) has the **same code** as `game/Update/Image0/eboot.bin`.

| File | Size | SHA-256 |
|---|---|---|
| `game/Base/Image0/eboot.bin` (base) | 171 590 564 | `771b08ecaf669222c9c26b6fdc0f5808868a89099bf4691f19b7ed2bf268e486` |
| `game/Update/Image0/eboot.bin` (1.25) | 217 920 913 | `43491b268031bd28c0cebedd452f72d324a57e5917212ffa7fb18ad5162a5da9` |
| `input/eboot.bin` (Ghidra) | 217 920 913 | `ca63520f5f2f972af68edf505c55109feab89e4fd3e7fe23726f315fae157f08` |

Both 1.25 files are decrypted ELF (`e_type 0xfe10`). They differ by **7 bytes, all in the ELF header**: the section-header
fields `e_shoff` (`0x28..0x2b`), `e_shnum` (`0x3c`) and `e_shstrndx` (`0x3e`), plus `0x3a`. They are zero in the update,
filled in `input/eboot.bin` (section table added by the decryption tool). Everything after the first 4 KiB page is identical.
So every address in `notes/re/` applies to the 1.25 update eboot.

Other update file: `Engine.Render.Core2.PlatformPs4.prx` SHA-256 `e60c5587cce6aaf058a69fb5d1b8d9ee37e393a87a22dc3684fc2b6895b11011`.

## Region

`package.mft` (base and update) says `GameRegion eu`. CLAUDE.md says US, from Content ID `UP0006-CUSA37423`.
Not resolved; kept as US in CLAUDE.md.

## Game data (update)

`game/Update/Image0/Data`: 12 GB Frostbite data (`initfs_Gen4b`, `Gen4b/`, `layout.toc`, `chunkmanifest`). Base data: 4.9 GB.

## Firmware compatibility (SDK version of each executable)

Read-only check on the original ELFs in `game/`. `sdk_version` comes from `PT_SCE_PROCPARAM` (`0x61000001`, eboot:
`size u64, magic "ORBI", entry_count u32, sdk_version u64`) or `PT_SCE_MODULE_PARAM` (`0x61000002`, modules:
`size u64, magic 0x23c13f4bf, sdk_version u64`). The merged copy `work/pkg/full_1.25` uses the **Update** file for all of them.

| File | Source in full_1.25 | Segment | SDK (Update) | SDK (Base) |
|---|---|---|---|---|
| `eboot.bin` | Update | SCE_PROCPARAM | `0x12508001` | `0x11508011` |
| `Engine.Render.Core2.PlatformPs4.prx` | Update | SCE_MODULE_PARAM | `0x12508001` | `0x11508011` |
| `sce_module/libc.prx` | Update | SCE_MODULE_PARAM | `0x12508001` | `0x11508011` |
| `sce_module/libSceFace.prx` | Update | SCE_MODULE_PARAM | `0x12508001` | `0x11508011` |
| `sce_module/libSceFios2.prx` | Update | SCE_MODULE_PARAM | `0x12508001` | `0x11508011` |
| `sce_module/libSceHand.prx` | Update | SCE_MODULE_PARAM | `0x12508001` | `0x11508011` |
| `sce_module/libSceNpCppWebApi.prx` | Update | SCE_MODULE_PARAM | `0x12508001` | `0x11508011` |
| `sce_module/libSceNpToolkit2.prx` | Update | SCE_MODULE_PARAM | `0x12508001` | `0x11508011` |
| `sce_module/libSceS3DConversion.prx` | Update | SCE_MODULE_PARAM | `0x12508001` | `0x11508011` |
| `sce_sys/about/right.sprx` | Update | none (no param segment) | — | — |

Raw `SCE_PROCPARAM` (Update eboot): `60 00 00 00 00 00 00 00 4f 52 42 49 05 00 00 00 01 80 50 12 00 00 00 00`.

Comparison:
- Console firmware 11.50 = `0x11500000`.
- **Base** executables: SDK `0x11508011` (SDK 11.508, firmware 11.50 family). Consistent with the console.
- **Update 1.25** executables: SDK **`0x12508001`** (SDK 12.508, firmware **12.50** family). **Newer than the console.**
- `param.sfo` `SYSTEM_VER` = `0x04700000` (4.70). It comes from the base copy made by the repack, so it does **not**
  reflect the update's real requirement. It cannot be used to judge compatibility.

Conclusion: the 1.25 update was built for firmware 12.50. Running it on 11.50 requires a backport (not done, pending decision).

## Backported eboot vs `input/eboot.bin` (FW 11.50)

Compared `work/backport/bp_1150/eboot.bin` (SHA-256 `cf72d4968dd3d8253e31fdcc7dd380096039f189c9e25650ab8598e2e3edfac5`)
with `input/eboot.bin`. Same size (217 920 913). **21 differing bytes, 4 ranges**; program headers (12) identical.

| File offset | Vaddr | Segment | Bytes | Meaning |
|---|---|---|---|---|
| `0x28..0x3e` | — | ELF header | 23 | `e_shoff`, `e_shnum`, `e_shstrndx` (+`0x3a`) zeroed: same section-table difference as Update vs `input/` (see above) |
| `0x9d94950..955` | `0x9d90950` | PT_LOAD #0 (R-X, code) | 6 | `ff 25 5a bb c8 01` → `b8 ff ff ff ff c3` (`mov eax,-1; ret`), import stub `oARLr0ca9N8` |
| `0x9d949f0..9f5` | `0x9d909f0` | PT_LOAD #0 (R-X, code) | 6 | `ff 25 0a bb c8 01` → `b8 ff ff ff ff c3`, import stub `fCWdlnmB1Ks` (unresolved on 11.50) |
| `0xb8a0010..13` | `0xbc00010` | PT_LOAD #1 (RW-, `SCE_PROCPARAM`) | 4 | SDK version `0x12508001` → `0x11508011` (bytes 8..15 of `ORBI` header: `01 80 50 12` → `11 80 50 11`) |

Everything else (all code, data, relocations, dynamic info) is byte-identical. Origin of the patches: `notes/re/00_backport_pipeline.md`.

Code differences: only the two 16-byte-aligned import stubs (PLT-style `jmp [rip+x]`). Only caller of both: `FUN_06d79cc0`
(pad init), per the pipeline note. No `notes/re/` fiche references these addresses (grep). Function names via Ghidra MCP: the two stubs are `fCWdlnmB1Ks` (`0x0ad909f0`) and `oARLr0ca9N8` (`0x0ad90950`), both only called from `FUN_06d79cc0`
(checked 2026-10-09, see `00_backport_pipeline.md`). They sit outside every fiche.

Conclusion: addresses, offsets and signatures of all fiches stay valid for the backported eboot. Only the 2 stubs differ,
and no hook may target them. Static comparison only: nothing here is `validé console`.
