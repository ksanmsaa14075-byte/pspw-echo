# RenderCore2 replay: set vertex streams (op 30) and the stream guard

Game version 1.29. No ReSkate `addr::` entry: the PC build has no hook here.

## Functions (IDA 1.29, read 2026-11-26)

| IDA | module offset | name | first 16 bytes | confidence |
|---|---|---|---|---|
| `0xA43B490` | `0xA03B490` | `rs_rc2_cmd_set_vertex_streams` (op 30) | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` | probable |
| `0xA43C560` | `0xA03C560` | `rs_rc2_cmd_return` (op 57) | `55 48 89 e5 41 56 53 48 89 f3 49 89 fe e8 3e a0` | probable |
| `0xA43B870` | `0xA03B870` | `rs_rc2_cmd_set_program` (op 34) | `55 48 89 e5 41 57 41 56 41 55 41 54 53 50 4c 8b` | probable |
| `0x4C34D0` | `0xC34D0` | replay loop (`sub_4C34D0`) | | probable |
| `0x7A7B560` | `0x767B560` | `rs_rc2_record_mesh_draws`, writes op 30 | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` | probable |

Only `0xA03B490` goes into `addr.h` (site `rc2_set_vertex_streams`, 32 bytes checked). Op 57 is the opcode constant
`ADDR_RC2_OP_RETURN`, with no address.

## Lu (disassembly)

Replay loop `sub_4C34D0` (rdi = interp):
`rsi=[interp]; while rsi < [interp+0x830]: call [interp+0x38+8*byte[rsi]] (rdi=interp-8, rsi)`, then reload `[interp]`.
The return value is ignored. The handler gets ctx = interp-8, so `[ctx+8]` is the current packet and the handler of op
`k` is `[ctx+0x40+8k]` (op 30 → `0xA43B490`, 34 → `0xA43B870`, 57 → `0xA43C560`, read in `rs_rc2_replay_init`).

Op 30 packet: `{u16 op=30, u16 size, u32 n, n × {u64 buf, u64 off, u32 size, u32 stride}}`, 24-byte entries from +8.
The handler never reads `n` or the packet size before its tail.

Handler body:
- `r13 = [ctx+0xAE0]` (program, set by op 34 = packet+8). `[[r13]+0x30](r13)` returns `{elements, count u32 at +8}`;
  it is called twice.
- `byte [program+0xD8] == 0xFF` → skip to the tail. `count == 0` → tail.
- Per 20-byte element: stream index `idx = u32 [el+4]`, format `byte [el+17]`.
  - `rax = [pkt+24idx+8]; rsi = [pkt+24idx+16]; if rax: rsi += [rax+0x158]` (`0xA43B5F2`).
  - `stride = [pkt+24idx+0x1C]`. If non-zero: `num_records = [pkt+24idx+0x18] / stride`.
    If zero: `num_records = sub_7C6EB70(fmt)` (`0xA43B560`), the element size: **not 0**.
  - `sub_9EA3D70(ctx+0xD40, base, fmt, stride, num_records)` builds the V#, copied to the ring allocated by
    `sub_9EA78E0`.
- Tail (`0xA43B65B`): `next = pkt + u16[pkt+2]; [ctx+8] = next; jmp [ctx+0x40+8*byte[next]]`. No end check.

Op 57 (`0xA43C560`): `call nullsub_106; [ctx+8] = pkt+8; ret`. It returns to the caller instead of chaining.

Writers (`rs_rc2_record_mesh_draws`, `sub_7A3DD40`): `n = (obj+642 & 0x7F)` mesh streams copied from `obj+152`, plus
one appended stream, written as entry `n-1` inside the packet. Nothing reads past the `n` entries except an element
whose `idx >= n`.

## Crash it guards (lu, Mirage `t25`)

The process faults at `e+0xa03b5f2` (`add rsi, [rax+0x158]`) on stream index 6: the entry is read past the packet.

**Validé console (2026-11-26, Mirage).** With the guard on, Mirage loads and plays at 30 fps, no crash. One single
program `0x10f53df9c0` (vtable `e+0xb801b60`, 5 elements) reads stream 6 against a 5-stream packet, continuously
(34817+ hits in one session). It is the only offender; the pad keeps it from faulting. Root cause (which merged shader
state binds this program to a 5-stream mesh) still to chase from this program pointer.

## Guard (`src/features/render/rc2_stream_guard.c`, option `rc2_stream_guard`)

Hook at the entry, 17 bytes displaced (`push rbp` … `sub rsp,0x38`, no RIP use). The hook:
1. Reads the program and its elements the same way as the handler, and takes the highest `idx`.
   - `0xD8 == 0xFF`, no elements, or `idx < n`: calls the original unchanged.
   - `idx >= 64`: logs and calls the original unchanged.
2. Otherwise copies the header and the `n` entries to a stack buffer and pads them to `idx+1` with
   `{buf 0, off 0, size 0, stride 4}`.
3. Sets the copy's `n` and size, then appends an op-57 packet `{57, 8, 0}`.
4. Calls the original with the copy. Its tail jumps to that op 57, which returns to the hook.
5. Sets `[ctx+8] = pkt + u16[pkt+2]`. The loop resumes at the game's next packet, as for any returning op.

The game's packet is never written.

Déduit, not tested:
- The pad has stride 4, not 0: with stride 0, `num_records` would be the element size and the base 0.
- With stride 4, `num_records = 0 / 4 = 0`. On GCN, an out-of-range buffer load returns 0 without a memory access.

Log: the program pointer, its vtable (`e+…`), its element count, the stream read and `n`, for the first 16 hits and then
every 1024th.

## Program object (IDA, 2026-11-26)

Vtable `e+0xb801b60` = IDA `0xBC01B60`; its ctor is `sub_468A50` (`0x468A50`), which caches the program by a crc32 of
its elements. The `vt+0x30` getter (`sub_467470`) is `return program + 600`: the elements pointer is at `program+0x258`
and the count at `program+0x260`. The ctor's crc32 hashes each 20-byte element over dwords at `+0`, `+4` (the stream
index), `+8`, `+12` and bytes `+16`, `+17` (the format), `+18`: so an element is `{u32 usage@0, u32 idx@4, u32 @8,
u32 @12, u8 @16, u8 format@17, …}`, 20 bytes. No readable shader-state name reachable from the program; it is keyed by
the element crc32, not a string.

## Open

- Which merged shader state gives this program to a mesh with fewer streams. Chase it from the logged program
  `0x10f53df9c0` / vtable `e+0xb801b60`.
- **Runtime data added (2026-11-26):** the guard now dumps once (first qualifying hit) every element
  (`usage / stream / off / kind / fmt`) and every packet stream (`buf / off / size / stride`), reads only. This tells a
  real required input the mesh lost at merge (a legit element on stream 6, meaning the merge dropped the 6th stream of a
  mesh the shader expects) from a corrupt stream index (an isolated idx 6 among 0-4). Awaiting a console log on Mirage.
- Guard **validé console** (Mirage). Root-cause fix in the merge still open.
