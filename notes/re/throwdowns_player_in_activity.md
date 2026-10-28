# GetPlayerIsInActivity (native `6dae8d15`) - confidence `sûr` (identity), `probable` (client-vars offsets)

IDA `eboot_129.i64`, 2026-10-28 (read-only study, IDA 9.4). Module offset (`addr.h`) = IDA - `0x400000`. SysV ABI (rdi, rsi, rdx, rcx, r8, r9);
the PC reference (`Build/20260929/native_throwdowns.h`, patch 0.32.2) is Windows x64. Nothing here is in `src/build/`; nothing is validated on console.

- PC: `native_throwdowns::player_in_activity` `0x834520`, prefix `40 55 48 83 ec 20 8b e9 ba 89 97 0f bf ...` (`mov edx,0xbf0f9789` = client realm). Hooked by `native_throwdowns.cpp` (`player_in_activity_hook`).
- Found from the native record: hash `0x6dae8d15` occurs once in the eboot, in the record at IDA `0xc593100` (SCE data, not RELRO). Record layout (same for all natives below):
  `+0 hash(u32)`, `+0x28 flags (low word 0x0008, bits 16.. = operand count)`, `+0x30 generic entry`, `+0x40 typed entry`, `+0x48 fast entry` (module offsets, add `0x400000`).
- The PC "implementation + typed fast thunk" are **three inlined copies** here (one body each, the PC calls one function):

| Entry | IDA | module offset | size | first 16 bytes (same prologue for the three, extend to 32 before hooking) |
|---|---|---|---|---|
| typed `bool(u32 playerId, ...)` = `rs_player_in_activity` | `0x254eed0` | `0x214eed0` | 319 | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` |
| generic `(xmm0, ?, bool** out, u32** args)` = `rs_player_in_activity_generic` | `0x2db3a30` | `0x29b3a30` | 339 | same |
| fast `(u32* id, bool* out, xmm0)` = `rs_player_in_activity_fast` | `0x2db3b90` | `0x29b3b90` | 329 | same |

- Proof (decompile): `v15 = 0xBF0F9789` (client realm hash) -> realm map lookup (`std::map` root `xmmword_C9FF030`, node key at `+32`, context at `+40`) -> player manager = `[ctx + dword_CC11A40]` (= `context_player_manager_offset`; the 1.29 `addr.h` already has this offset family) -> vector of local players at `manager+0x78 .. +0x80` (**same offsets as PC**, `native_throwdowns.cpp:133`) -> loop calling virtual slot `+0x18` (PC reads the vtable at `+0x10`, so **the vtable slot differs**) until it equals the id -> result byte `[player - dword_CBF6B70 + dword_C52B458 + 244]`.
- PC difference: PC `ClientPlayerVars` has `group +0x100`, `in_activity +0x104`, `idle +0x108` (written by `NativeActivityUiLease`). On PS4 the flag is at `+244 = 0xf4` and PlayerId at `+232` (`rs_player_id`). Do **not** reuse `0x100/0x104/0x108`; the group / idle offsets are **not** found (`à vérifier`).
- Hook plan: replace all three entries (or the record's three pointers, but a record in DATA is writable only after `mprotect`).
