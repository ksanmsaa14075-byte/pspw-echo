# Throwdown mode availability (PC `mode_available`) - NOT FOUND

IDA `eboot_129.i64`, 2026-10-28 (read-only study, IDA 9.4). Module offset (`addr.h`) = IDA - `0x400000`. SysV ABI (rdi, rsi, rdx, rcx, r8, r9);
the PC reference (`Build/20260929/native_throwdowns.h`, patch 0.32.2) is Windows x64. Nothing here is in `src/build/`; nothing is validated on console.

- PC: `mode_available` `0x807130`, `bool(const char* const* mode)`, prefix `40 53 48 83 ec 20 48 8b d9 48 8d 4c 24 38 e8 ...` (calls `current_context` then the catalogue). ReSkate hooks it to answer `JamSession`, `SpotBattle`, `ThrowdownSkate` offline.
- Not located. Mode ids (`JamSession`, `SpotBattle`, `ThrowdownSkate`) are **not strings of the eboot** (EBX / script data). Present: `throwdown` (`0xa52d3af`, used only by `sub_20C0FC0`, 22 KB), protobuf names `dingo.data.game.throwdowns.v1.{Mode,Parameter,ModeParameter,Instance}` (`0xa5a3acf..` registered in `sub_35C4A00` and `sub_35C62E0`), presentables `PresentablesContainerMode` (`0x3f18550`, `0x3f18a70`), `DingoThrowdownSettings` (class found, `settings_throwdowns_timeouts.md`).
- Candidates to inspect next: methods of the throwdown service created in `0x23d7c90` (it stores the container at `this[58]`); `sub_20C0FC0` (xref of `throwdown`).
