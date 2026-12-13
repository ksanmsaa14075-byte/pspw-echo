# mods — the game's data reads (io_profile)

PLT stubs of the two imports the game reads its data through (eboot 1.29, IDA = offset + 0x400000). Both are
`jmp [rip+rel32]` to the GOT slot; `hook_got_import` swaps the slot. Read in IDA 2026-12-13. Confiance : **sûr** (stubs
named by the import table); hooked observe-only, not yet run on console.

| Site | Offset | IDA | Bytes | Callers |
|---|---|---|---|---|
| `kernel_aio_submit_read_plt` | `0xa041170` | `j_sceKernelAioSubmitReadCommands` 0xA441170 | `ff 25 72 67 e0 01` | `sub_4F5C150`, `sub_4F5C430` |
| `kernel_pread_plt` | `0xa041bf0` | `j_sceKernelPread` 0xA441BF0 | `ff 25 32 62 e0 01` | `sub_A1231F0`, `sub_A126160` (7 sites) |

## AsyncExecutor

`sub_4F5C150` / `sub_4F5C430` take an op from a pool (allocated as `"AsyncExecutorAsyncOps"`), fill one request on the
stack and submit it alone: `sceKernelAioSubmitReadCommands(req, 1, 2, ids)`. The request, as filled:

| Offset | Field |
|---|---|
| +0x00 | offset (u64) |
| +0x08 | nbyte (u64) |
| +0x10 | buffer |
| +0x18 | result (`op + 16`) |
| +0x20 | fd (i32) |

That is `SceKernelAioRWRequest`. Completion: `j_sceKernelAioWaitRequests` (`sub_4F5BEA0`) and
`sceKernelAioPollRequest`.

## Use

`src/features/mods/io_profile.c`: counts each request's bytes on its file (fstat: `st_dev` of `/data` = the patch and
the mods' files, anything else = the game package), logs MB per 2 s and, at each level's end of load, the totals and
the most-read files with their size (to find them in the patch listing).
