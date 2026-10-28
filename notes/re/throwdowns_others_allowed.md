# Throwdowner system gate (native `7d0a4c0e`) - confidence `sûr`

IDA `eboot_129.i64`, 2026-10-28 (read-only study, IDA 9.4). Module offset (`addr.h`) = IDA - `0x400000`. SysV ABI (rdi, rsi, rdx, rcx, r8, r9);
the PC reference (`Build/20260929/native_throwdowns.h`, patch 0.32.2) is Windows x64. Nothing here is in `src/build/`; nothing is validated on console.

- PC: `others_throwdowns_allowed` `0x7aaec0` (system `+0x100` set -> answer at `+0xfa`; "other players' drops show only when true").
- Record IDA `0xc55b008`, hash `0x7d0a4c0e`. Entries: generic `0x2a1ec10` (105 B), fast `0x2a1ec80` (102 B), typed `0x2462140` (93 B, `bool()`, = `rs_others_throwdowns_allowed`).
  Bytes: generic `55 48 89 e5 53 50 48 89 f3 66 66 66 64 48 8b 04`, fast `55 48 89 e5 53 50 48 89 fb 66 66 66 64 48 8b 04`, typed `55 48 89 e5 66 66 66 64 48 8b 04 25 00 00 00 00`.
- Proof: decompile of the typed one: TLS (`fs:0`) object, `result = 1; if byte[tls + dword_CA4E0F8 + 256] != 0 { p = dword_CA4E0F8 + tls; if (p) result = byte[p + 250] }` = PC offsets `+0x100` / `+0xfa` **identical**. The backend response writer (PC `0x7ab990`) is not looked for.
- Hook: three entries (the PC hooks the one implementation).
