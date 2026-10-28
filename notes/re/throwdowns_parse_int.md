# ParseInt (native `09586973`) - confidence `sûr`

IDA `eboot_129.i64`, 2026-10-28 (read-only study, IDA 9.4). Module offset (`addr.h`) = IDA - `0x400000`. SysV ABI (rdi, rsi, rdx, rcx, r8, r9);
the PC reference (`Build/20260929/native_throwdowns.h`, patch 0.32.2) is Windows x64. Nothing here is in `src/build/`; nothing is validated on console.

- PC: `parse_int` `0x864dc0` = `mov rcx,[rcx]; jmp [atoi]` (ReSkate `grouped_number.h` replaces it to read `1,234` style scores).
- Record IDA `0xc5b1678`: typed `0x25b1130` (`rs_parse_int`, 15 B: `48 8b 3f ba 0a 00 00 00 31 f6 e9 a1 fd e8 07 90`, = `mov rdi,[rdi]; mov edx,10; xor esi,esi; jmp strtoul`), generic `0x2ece710` (39 B, `55 48 89 e5 53 50 48 8b 02 ba 0a 00 00 00 48 89`), fast `0x2ece740` (33 B). Decompile: `**out = Stoul(**args, 0, 10)`.
- Hook the three (15 B typed is too short for a normal inline hook; patch the record entries or use a trampoline patch with enough room - `à vérifier`).
