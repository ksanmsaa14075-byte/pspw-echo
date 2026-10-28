# SetLeaderboardPlayerScore and row write (native `3339e0b8`) - confidence `sûr`

IDA `eboot_129.i64`, 2026-10-28 (read-only study, IDA 9.4). Module offset (`addr.h`) = IDA - `0x400000`. SysV ABI (rdi, rsi, rdx, rcx, r8, r9);
the PC reference (`Build/20260929/native_throwdowns.h`, patch 0.32.2) is Windows x64. Nothing here is in `src/build/`; nothing is validated on console.

- PC: `leaderboard_score` `0x8109f0` (`(Leaderboard*, bool add, u32 playerId, float score)`), `component_lookup` `0x7215d0` (+ `leaderboard_manager_type` `0x7225350`), `leaderboard_write` `0x810a70` (`(manager*, const u64* key, bool add, u32 playerId, float)`), `leaderboard_event_handle` `0x801860`.
- Record IDA `0xc577128` (4 operands): generic `0x2b543c0` (147 B, `55 48 89 e5 41 57 41 56 53 50 48 8b 02 48 8b 00`), typed `0x2b44690` (`rs_leaderboard_score`, 126 B, `55 48 89 e5 41 57 41 56 53 50 48 8b 07 89 d3 41`), fast `0x2b54460`.
- Proof: the generic reads `lb = **a3`, `entity value = *(lb + 88)` (**= PC `leaderboard+0x58`**), `manager = rs_component_lookup(value, &qword_CA606C8)` (`0x2322c00`, 492 B, `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec`; `qword_CA606C8` = leaderboard manager TypeInfo, PC `0x7225350`), then `rs_leaderboard_write(manager, lb + 56, add, playerId, score)` (`0x24c7860`, 874 B, `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec`): searches the key in `manager+120..+128` (**= PC `+0x78..+0x80`**), index = `(pos - begin) >> 3`, builds the networked event (type `qword_CA601D8`) and sends it with the vtable `+352` dispatcher.
- `rs_leaderboard_event_handle` `0x24c55c0` (270 B) takes **no manager argument** here (PC `u32(manager*)`): it re-queries the component context from `a1+56`. Signature difference to handle.
