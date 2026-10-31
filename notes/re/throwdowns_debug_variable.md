# Developer-variable native `bc999b66` (`Throwdowns.SinglePlayerQueue`) - confidence `probable`

IDA `eboot_129.i64`, 2026-10-28 (read-only study, IDA 9.4). Module offset (`addr.h`) = IDA - `0x400000`. SysV ABI (rdi, rsi, rdx, rcx, r8, r9);
the PC reference (`Build/20260929/native_throwdowns.h`, patch 0.32.2) is Windows x64. Nothing here is in `src/build/`; nothing is validated on console.

- PC: `debug_variable_row` `0x7159028` (row `{u32 hash +0, ptr +8}`) pointing to the shared "return the default" stub `0x2d70d60`; ReSkate rebinds the row pointer (not a function hook).
- PS4: the hash occurs once, at IDA `0xbfbd498` in `SCE_RELRO` (**row layout reversed: `{ptr +0 = 0x59a3dc0 (module), u32 hash +8 = 0xbc999b66, u32 1 +0xc}`**, so the pointer is at `0xbfbd490`). Static initializer `sub_5DA68F0` (xref `0x5da6f06`) registers each row into a global list at boot.
- Stub: `0x5da3dc0` (`rs_devvar_bool_stub`, 6 B, **not unique-hookable**: `0f b6 06 88 02 c3` = `movzx eax,byte[rsi]; mov [rdx],al; ret`), SysV `(rdi = const char** name, rsi = const T* fallback, rdx = T* out)`. It is a **1-byte (bool)** copy and only this row references it (`find qword` = one hit), unlike the shared u32 stub of the PC. A u32 variant (`0x5da3dd0`) is a different row.
- Port: patch the row pointer at `0xbfbd490` (module `0xbbbd490`, RELRO: needs `mprotect`) to a replacement that writes **one byte**. Hooking the 6-byte stub is impossible. Whether the row address is copied into the registry list before `plugin_load` (so a late patch of the row still takes effect) is not checked: `à vérifier`.

## 2026-10-31: registration path - the row is read through its address

- The static initializer stores **the row's address** (`lea rax, off_BFBD490` at `0x5da6f06`; node `qword_CBD85A8 = &row`, linked into
  the global list head `qword_CBD2E58`). That list is the engine's generic static-registration list (851 xrefs; the
  SendNetworkedEvent registration `sub_2364590` uses it too). So the pointer is **not copied at static-init time**: a patch of
  `0xbfbd490` made in `plugin_load` (before the first level and its graphs) is seen by whatever resolves the list later.
- When the resolver copies `row+0` into the graph native table is not located (consumer of `qword_CBD2E58` not identified):
  patch **before** the first level loads; a patch after a graph bound the native would not reach that graph. `à vérifier` on console
  (log line "single-player queue enabled" in the queue-timer rule).
