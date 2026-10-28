# GetUIPlayerInfoByPlayerId (native `50b5ebff`) - confidence `probable`

IDA `eboot_129.i64`, 2026-10-28 (read-only study, IDA 9.4). Module offset (`addr.h`) = IDA - `0x400000`. SysV ABI (rdi, rsi, rdx, rcx, r8, r9);
the PC reference (`Build/20260929/native_throwdowns.h`, patch 0.32.2) is Windows x64. Nothing here is in `src/build/`; nothing is validated on console.

- PC: `player_info` `0x793080` (`u64(u32 playerId)`: reads the `UIPlayerService` global, then `service_player_info` `0x6d9780`, a hash-table lookup `id % bucket_count`).
- **PS4 has no `UIPlayerService` table**: the lookup is `rs_model_find(*(uiManager + 0x138), &rs_player_info_type, *playerIdPtr, 0xA941E23F, 0)` (`rs_ui_manager` `0xca2e2d0`).
- Record IDA `0xc5d0cc8`, hash `0x50b5ebff`. Entries: typed `0x23f4020` (module `0x1ff4020`, **no IDA function before this study**; I created `rs_player_info_find_typed`, 45 B, leaf, signature `u64 (u64* playerId)`), bytes `48 8b 05 a9 a2 63 0a 48 85 c0 74 1e 48 8b 17 48` (rip-relative, unique); generic `0x2fec020` (71 B, `55 48 89 e5 53 50 48 8b 05 a3 22 a4 09 48 89 f3`); fast `0x2fec070` = existing `rs_player_info_find` (65 B).
- Why "probable" and not "sûr": the name is inferred from the PC role (same record shape, same type `rs_player_info_type` as the local-player getter `rs_player_info_local`, key = PlayerId). The PlayerId is passed **by pointer, 64-bit**, not a `u32` value as on PC.
- Port consequence: the ReSkate `service_player_info_hook` has no analogue; hook the typed entry (and maybe the fast one) and answer from the OrbiSkate roster with a model created by `rs_model_create` (as the player card already does).
