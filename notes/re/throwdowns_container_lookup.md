# `throwdowns_v1` container lookup - confidence `sûr`

IDA `eboot_129.i64`, 2026-10-28 (read-only study, IDA 9.4). Module offset (`addr.h`) = IDA - `0x400000`. SysV ABI (rdi, rsi, rdx, rcx, r8, r9);
the PC reference (`Build/20260929/native_throwdowns.h`, patch 0.32.2) is Windows x64. Nothing here is in `src/build/`; nothing is validated on console.

- PC: `container_lookup` `0x84dc60`, prefix `48 89 5c 24 10 57 48 83 ec 30 48 8d 99 90 04 00 00 ...` (`lea rbx,[rcx+0x490]` = the services object's lock/container map).
- IDA `0x23dbf80` (module `0x1fdbf80`), size 353. First 16 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` (extend to 32).
- Proof: only user of the string `throwdowns_v1` (`0xa563410`): `v2 = a1 + 1168` (**= 0x490, same as PC**), mutex lock, builds a 16-byte key from the literal `"throwdowns_v1"` (13) with `sub_44BB970`, binary search in the sorted `{key, value}` array at `a1+1128..1136`, unlock, returns the value or 0. Callers: `0x23d7c90` (big service initializer, caches the container at `this[58]`), `0x258bfa0`, `0x258cbe0` (see `throwdowns_parameters_request.md`).
- `a1` is the realm's backend services object: `qword_CAA09C8` for client realm `0xbf0f9789`, `qword_CA30E98` for realm `0x98bdf455` (same selector as `progression_challenge_requests.md`).
- Use: ReSkate `parameters_hook` calls it to test "does a real backend answer?".
