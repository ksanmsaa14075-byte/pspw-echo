# Throwdown mode availability (PC `mode_available`) - NOT FOUND

IDA `eboot_129.i64`, 2026-10-28 (read-only study, IDA 9.4). Module offset (`addr.h`) = IDA - `0x400000`. SysV ABI (rdi, rsi, rdx, rcx, r8, r9);
the PC reference (`Build/20260929/native_throwdowns.h`, patch 0.32.2) is Windows x64. Nothing here is in `src/build/`; nothing is validated on console.

- PC: `mode_available` `0x807130`, `bool(const char* const* mode)`, prefix `40 53 48 83 ec 20 48 8b d9 48 8d 4c 24 38 e8 ...` (calls `current_context` then the catalogue). ReSkate hooks it to answer `JamSession`, `SpotBattle`, `ThrowdownSkate` offline.
- Not located. Mode ids (`JamSession`, `SpotBattle`, `ThrowdownSkate`) are **not strings of the eboot** (EBX / script data). Present: `throwdown` (`0xa52d3af`, used only by `sub_20C0FC0`, 22 KB), protobuf names `dingo.data.game.throwdowns.v1.{Mode,Parameter,ModeParameter,Instance}` (`0xa5a3acf..` registered in `sub_35C4A00` and `sub_35C62E0`), presentables `PresentablesContainerMode` (`0x3f18550`, `0x3f18a70`), `DingoThrowdownSettings` (class found, `settings_throwdowns_timeouts.md`).
- Candidates to inspect next: methods of the throwdown service created in `0x23d7c90` (it stores the container at `this[58]`); `sub_20C0FC0` (xref of `throwdown`).

## 2026-10-31: FOUND - confidence `sûr`

Solo-layer study (read-only, IDA 9.4, `eboot_129.i64`). The 2026-10-28 search looked for the mode-id strings; the native is found
through its **record hash** instead.

- PC record: `objdump` of the reference `Skate.exe` (pointer search for `0x140807130`): the record holding `mode_available` has
  hash **`0xb95a0219`** (`+0`), `08 00 02 00` flags word, typed entry `0x140807130` at `+0x40`.
- PS4 record: the hash `19 02 5a b9` occurs once, at IDA `0xc575d08` (DATA, same record layout as `throwdowns_player_in_activity.md`):
  `+0x30` generic `0x2752010`, `+0x40` typed `0x20c0df0`, `+0x48` fast `0x2752120` (module offsets as stored). Slot addresses:
  IDA `0xc575d38` / `0xc575d48` / `0xc575d50` (module `0xc175d38` / `0xc175d48` / `0xc175d50`).

| Entry | IDA | module | size | first 16 bytes (32 in brackets) | IDA name |
|---|---|---|---|---|---|
| typed `bool(const char* const* mode)` | `0x24c0df0` | `0x20c0df0` | 254 | `55 48 89 e5 41 57 41 56 41 54 53 48 89 fb 66 66` (`66 64 48 8b 04 25 00 00 00 00 80 b8 78 fb ff ff`) | `rs_throwdown_mode_available` |
| generic `(ctx, bool** out, const char*** args)` | `0x2b52010` | `0x2752010` | 269 | `55 48 89 e5 41 57 41 56 41 55 41 54 53 50 48 89` (`f3 4c 8b 32 66 66 66 64 48 8b 04 25 00 00 00 00`) | `rs_throwdown_mode_available_generic` |
| fast | `0x2b52120` | `0x2752120` | 266 | `55 48 89 e5 41 57 41 56 41 55 41 54 53 50 48 89` (`f3 49 89 fe 66 66 66 64 48 8b 04 25 00 00 00 00`) | `rs_throwdown_mode_available_fast` |

- Proof (decompile of the typed entry, the other two inline the same body): `ctx = [fs:0 - 1168]`; `sys = ctx + dword [rs_challenge_owner_offset]`
  (`0xca39a60`, = PC `challenge_owner_offset` `0x7201838`, the very global the PC `mode_available` reads at `0x140807130`); returns false
  unless `byte [sys + 624]` (PC `+0x268`, **PS4 `+0x270`**); then djb2-xor of the mode string (`5381; h = c ^ (h*33)`, PC: same),
  bucket `h % [sys+184]` in `[sys+176]` (**= PC `+0xb0/+0xb8`**), `strcmp` along the chain (`+0x10` next), true when found.
  The PC splits the lookup into `0x1407934d0`; on PS4 it is inlined in each entry.
- Same TLS "system" as `progression_challenge_owner.md` (the `+0x270` flag is that note's "used only if `byte [owner+0x270] != 0`").
- The typed entry has **no code xref**; besides its record it is stored at IDA `0xc535bc8` (DATA, a `{0x08, fn, 0, 0x1cd3580}` table,
  purpose unknown, `à vérifier` whether the VM reaches the native through it).
- Port: replace the three record slots (DATA, as `triggers.c` does for the readiness natives) or hook the typed body (prologue
  `55 48 89 e5 ...`, no RIP-relative byte in the first 14). Answer true for `JamSession`, `SpotBattle`, `ThrowdownSkate` when the
  original says false. Whether the mode-select flow on 1.29 asks these exact ids is game data: `à vérifier` by logging the strings.

## 2026-10-31: stage 0 probe (in `src/build/ps4-1.29/addr.h`)

Slots used by `src/features/throwdowns/probe.c` (log only): module `0xc175d38` (generic, `0x2752010`) and `0xc175d50` (fast,
`0x2752120`), segment DATA (RW). Signatures from the disassembly: generic `(ctx, bool **out, const char ***args)` (`r14 = [rdx]`,
`r14 = [r14]` = the mode string), fast `(const char **mode, bool *out)` (`r14 = rdi`, `r14 = [r14]`). 32 bytes as in the table
above (generic `... 48 89 f3 4c 8b 32 ...`, fast `... 48 89 f3 49 89 fe ...`). The typed entry and its `0xc535bc8` table are not
wrapped: if the probe logs nothing while the picker is open, the VM reaches the native through them (open question 5 of the plan).
