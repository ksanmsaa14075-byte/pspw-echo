# SetMpActivityParticipants / OrderPlayerIdsByParticipants (natives `d3618745`, `1781cc70`) - confidence `sûr`

IDA `eboot_129.i64`, 2026-10-28 (read-only study, IDA 9.4). Module offset (`addr.h`) = IDA - `0x400000`. SysV ABI (rdi, rsi, rdx, rcx, r8, r9);
the PC reference (`Build/20260929/native_throwdowns.h`, patch 0.32.2) is Windows x64. Nothing here is in `src/build/`; nothing is validated on console.

- PC: `set_participants` `0x811de0` (prefix `40 55 53 41 55 48 8d 6c 24 80 48 81 ec 80 01 00 00`), `order_participants` `0x813660`; `participants_changed` `0x810e30` (not found, see below).
- Records IDA `0xc57d9c8` (`d3618745`) and `0xc57dbf8` (`1781cc70`). Generic and typed entries are **not IDA functions** (`0x2c22aa0`, `0x2c07e00`: `mov rax,[rdx]; ...; jmp sub_24DD290`), the fast entries are (`0x2c22ad0`, `0x2c22c80`, 23 B: `48 8b 07 48 85 c0 74 08 48 8b 38 e9 ...`) and tail-jump to the implementations.
- Implementations: `0x24dd290` = `rs_set_mp_activity_participants` (`(component*, const u32Array*)`, 1669 B) and `0x24dde80` = `rs_order_participants` (1684 B). Both start `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec`. They are the same sizes as the PC pair (stack frames `0x180`/`0x130`) and call `rs_query_context_construct` (`0x5127da0`) first, like the PC participants component.
- Proof is structural (record + argument shape + callers `0x24dbb30`, `0x24dd920`, `0x24db6d0` = sibling participant-component methods); the semantics (turn order = list order) come from ReSkate comments only: `à vérifier` by behaviour (log the arrays).
- `participants_changed` (MPParticipantsChanged post): **not found**. Candidates: `0x24dd920` (5154 B) and `0x24db6d0` (5968 B), siblings called by set_participants; neither contains the event-send pattern, so it is probably a small function called by them.
