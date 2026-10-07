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
