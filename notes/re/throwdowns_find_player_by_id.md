# FindPlayerById (native `55dbc76a`) - confidence `sûr`

IDA `eboot_129.i64`, 2026-10-28 (read-only study, IDA 9.4). Module offset (`addr.h`) = IDA - `0x400000`. SysV ABI (rdi, rsi, rdx, rcx, r8, r9);
the PC reference (`Build/20260929/native_throwdowns.h`, patch 0.32.2) is Windows x64. Nothing here is in `src/build/`; nothing is validated on console.

- PC: `find_player_by_id` `0x8545d0`, `PlayerRef*(PlayerRef* out, u32 id)`.
- Record IDA `0xc5a4e90`. Impl = typed `0x258d8e0` (`rs_find_player_by_id`, 722 B, `55 48 89 e5 41 57 41 56 53 48 83 ec 18 4c 8b 3d`), `(PlayerRef* out, u32 id)`; generic `0x2e58650` (152 B), fast `0x2e586f0` (146 B).
- Proof: TLS context, realm hash; **server** (`0x98bdf455`): player vector at `[ctx + dword_CC11A40] +200 .. +208` (**= PC `+0xc8/+0xd0`**), **client**: `+0x78 .. +0x80` (= PC). The result is a shared pointer (refcount at `+8`) like the PC `PlayerRef`.
- Same family: `rs_find_player_by_name` `0x254df20` (587 B, `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec`, `(PlayerRef* out, String* name)`, strcmp of `name` against the name at `player - dword_CC05048 + dword_C531A90 + 96`; PC `find_player_by_name` `0x834d90`), `rs_player_id` `0x258d820` (179 B, `55 48 89 e5 41 56 53 48 8b 07 31 db 48 85 c0 74`, `u32(PlayerRef**)`: server `player - dword_CC05048 + dword_C531AD8 + 104` (**= PC `+0x68` identity read**), client `player - dword_CBF6B70 + dword_C52B458 + 232`; PC `player_id` `0x854b90`), `rs_player_id_by_name` `0x258e080` (290 B, `55 48 89 e5 41 57 41 56 41 54 53 48 83 ec 10 4c`; PC `player_id_by_name` `0x854aa0`). Their records: `FindPlayerByName` not identified by hash; PlayerId `bc02374d` at `0xc5a4e20`, PlayerIdByName `0b2f3855` at `0xc5a5130`.
- Not found: `player_persona_id` (PC `0x822170`, `GetPlayerPersonaId`), hash unknown.
