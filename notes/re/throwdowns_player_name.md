# GetPlayerName (native `c4f60162`) and variant (`33c6ca2a`) - confidence `sûr`

IDA `eboot_129.i64`, 2026-10-28 (read-only study, IDA 9.4). Module offset (`addr.h`) = IDA - `0x400000`. SysV ABI (rdi, rsi, rdx, rcx, r8, r9);
the PC reference (`Build/20260929/native_throwdowns.h`, patch 0.32.2) is Windows x64. Nothing here is in `src/build/`; nothing is validated on console.

- PC: `player_name` `0x820fe0` (`(const PlayerRef*, String* out)`, prefix `48 89 5c 24 08 57 48 83 ec 20 48 8b d9 48 8b fa ...`), `throwdown_debug_text::player_name_raw` `0x821100` for the `33c6ca2a` one.
- Record `c4f60162` at IDA `0xc58aa78`: generic `0x2d88bf0` (11 B, `48 8b 3a 48 8b 36 e9 55 cd 79 ff 90 ...`, tail-jump), typed/impl `0x2525950` (`rs_player_name`, 385 B, `55 48 89 e5 41 57 41 56 53 48 83 ec 18 4c 8b 3d`), fast `0x2d88c00` (5 B jmp).
  Record `33c6ca2a` at `0xc58aa08`: impl `0x25257a0` (`rs_player_name_alt`, 432 B, same 16 first bytes): client = string at `[player's component + 648]` clear `&~4` pointer `+24`; server = SSO string at `player+40`.
- Proof (`rs_player_name`): per realm. Client (`0xbf0f9789`): the name `char[]` is **inside** the player at `player - dword_CBF6B70 + dword_C52B410 + 192`; server (`0x98bdf455`): `player - dword_CC05048 + dword_C531A90 + 96`; copied with `rs_string_assign`; empty -> `byte_C8BC348`. The server-side `dword_CC05048` is the existing `ADDR_PLAYER_PARENT_OFFSET`, `dword_C531A90` the existing `ADDR_PLAYER_COMPONENT_OFFSET`.
- Note: the target EID of every networked event is the **djb2 hash of this client name** (`h = 5381; h = c ^ (h + 32*h')`), see `throwdowns_network_event.md`.
