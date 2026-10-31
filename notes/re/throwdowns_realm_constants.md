# Realm hashes and player layouts used by all throwdown natives - confidence `sûr`

IDA `eboot_129.i64`, 2026-10-28 (read-only study, IDA 9.4). Module offset (`addr.h`) = IDA - `0x400000`. SysV ABI (rdi, rsi, rdx, rcx, r8, r9);
the PC reference (`Build/20260929/native_throwdowns.h`, patch 0.32.2) is Windows x64. Nothing here is in `src/build/`; nothing is validated on console.

- Client realm hash `0xbf0f9789` (`-1089497207`) = PC `client_realm` (same). **Server realm hash on PS4 is `0x98bdf455` (`-1732356779`), PC `0x98be5555`**: any literal copied from `native_throwdowns.cpp` (`server_realm = 0x98be5555`) is wrong here.
- Context type field: `dword_C9FEF48` (`context_type_offset`); realm map: `qword_C9FF020` header, root `xmmword_C9FF030`; services per realm: client `qword_CAA09C8`, server `qword_CA30E98`; game contexts `ADDR_REALM_CONTEXTS`.
- Player manager offset in the context `dword_CC11A40` (`context_player_manager_offset`): vectors client `+0x78/+0x80`, server `+0xc8/+0xd0` (same as PC).
- Player embedded structs (offset registered in `dword_*`): client `- dword_CBF6B70 + dword_C52B410` (name `+192`, profile `+648`) and `+ dword_C52B458` (PlayerId `+232`, in-activity `+244`); server `- dword_CC05048 + dword_C531A90` (name `+96`) and `+ dword_C531AD8` (PlayerId `+104`).
- VM (expression graphs): `execute_expression` (`addr.h`, module `0x1341d80`) takes `vm`; `vm+0x30` instance, `vm+0x38` resource (`resource+0x10` graph hash, `+0x20` ten-u32 layout) - as PC. Graph hashes / layouts of `native_throwdowns.cpp` and `native_flag_session.cpp` live in game data (EBX), not in the eboot: they cannot be verified statically.

## 2026-10-31: `ADDR_CONTEXT_REALM_OFFSET` (module `0xc5fef48`)

The context type field global `dword_C9FEF48` is now in `src/build/ps4-1.29/addr.h` (stage 0 probe logs the realm of the calling
thread). Proof (disassembly of `rs_send_networked_event`, IDA `0x233984f..0x2339885`): `rax = fs:0; cmp byte [rax-0x488], 0;
rax = [rax-0x490]; ecx = dword_C9FEF48; cmp dword [rax+rcx], 0BF0F9789h`. Same TLS context read as
`progression_challenge_owner.md` (`[fs:0 - 1168]`, guard byte `[fs:0 - 1160]`).
