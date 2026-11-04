# GetUIPlayerInfoByPlayerId (native `50b5ebff`) - confidence `probable`

IDA `eboot_129.i64`, 2026-10-28 (read-only study, IDA 9.4). Module offset (`addr.h`) = IDA - `0x400000`. SysV ABI (rdi, rsi, rdx, rcx, r8, r9);
the PC reference (`Build/20260929/native_throwdowns.h`, patch 0.32.2) is Windows x64. Nothing here is in `src/build/`; nothing is validated on console.

- PC: `player_info` `0x793080` (`u64(u32 playerId)`: reads the `UIPlayerService` global, then `service_player_info` `0x6d9780`, a hash-table lookup `id % bucket_count`).
- **PS4 has no `UIPlayerService` table**: the lookup is `rs_model_find(*(uiManager + 0x138), &rs_player_info_type, *playerIdPtr, 0xA941E23F, 0)` (`rs_ui_manager` `0xca2e2d0`).
- Record IDA `0xc5d0cc8`, hash `0x50b5ebff`. Entries: typed `0x23f4020` (module `0x1ff4020`, **no IDA function before this study**; I created `rs_player_info_find_typed`, 45 B, leaf, signature `u64 (u64* playerId)`), bytes `48 8b 05 a9 a2 63 0a 48 85 c0 74 1e 48 8b 17 48` (rip-relative, unique); generic `0x2fec020` (71 B, `55 48 89 e5 53 50 48 8b 05 a3 22 a4 09 48 89 f3`); fast `0x2fec070` = existing `rs_player_info_find` (65 B).
- Why "probable" and not "sûr": the name is inferred from the PC role (same record shape, same type `rs_player_info_type` as the local-player getter `rs_player_info_local`, key = PlayerId). The PlayerId is passed **by pointer, 64-bit**, not a `u32` value as on PC.
- Port consequence: the ReSkate `service_player_info_hook` has no analogue; hook the typed entry (and maybe the fast one) and answer from the OrbiSkate roster with a model created by `rs_model_create` (as the player card already does).

## 2026-10-31: CORRECTION - the native above is not `player_info`; the real one found - confidence `sûr`

Solo-layer study (read-only). Record hashes compared with the reference `Skate.exe` (`objdump`/pointer search):

- PC `player_info` `0x140793080` sits in the record with hash **`0xac72da4d`**. The `0x50b5ebff` record points (PC) to `0x1407930a0`,
  the next function: `mov rdx,rcx; ...; mov rdx,[rdx]; jmp 0x1406d9750`, a lookup keyed by a **64-bit value by pointer**. So
  `0x23f4020` (`rs_player_info_find_typed`, model registry, key `*u64`) is that sibling, **not** GetUIPlayerInfoByPlayerId. IDA comment
  added on it; its name is left as it was (other code may cite it).
- PS4 record `0xac72da4d`: IDA `0xc5d06a8` (DATA). Slots `+0x30` generic `0x2beba30`, `+0x40` typed `0x1ff3ad0`, `+0x48` fast `0x2beba90`
  (module offsets); slot addresses IDA `0xc5d06d8` / `0xc5d06e8` / `0xc5d06f0`.

| Entry | IDA | module | size | first 16 bytes | IDA name |
|---|---|---|---|---|---|
| typed `u64(u32 playerId)` (edi, by value) | `0x23f3ad0` | `0x1ff3ad0` | 82 | `4c 8b 05 f9 a7 63 0a 4d 85 c0 74 40 41 8b 70 20` | `rs_ui_player_info_by_id` |
| generic `(ctx, u64* out?, u32** args)` | `0x2feba30` | `0x2beba30` | ~0x60 | `4c 8b 0d 99 28 a4 09 4d 85 c9 74 49 48 8b 02 45` | `rs_ui_player_info_by_id_generic` |
| fast `(u32* id, u64* out)` | `0x2feba90` | `0x2beba90` | 85 | `4c 8b 0d 39 28 a4 09 4d 85 c9 74 43 8b 0f 45 8b` | `rs_ui_player_info_by_id_fast` |

- **None of the three was an IDA function**: created locally with `add_func` (no re-analysis). The generic one ends where the
  existing `sub_2FEBA70` starts (IDA split its tail; harmless).
- Proof (disassembly of `0x23f3ad0`): `r8 = [rs_ui_manager]` (`0xca2e2d0`, = PC `UIPlayerService` global `0x1471f5ef0`); null -> 0;
  `idx = edi % [r8+0x20]`; walk `[[r8+0x18] + idx*8]`, `cmp [node], edi`, next `[node+0x10]`; returns `[node+8]` (the UI model) or 0.
  This is the PC pair `player_info` + `service_player_info` (`0x6d9780`) inlined: **bucket array `+0x18`, count `+0x20` on PS4**
  (PC `+0x20` / `+0x28`). The table is a member of the UI manager, as on PC.
- `service_player_info` as a separate function: **not found** (no small function with this hash walk; scan of every function
  <= 200 B with `div` + `+18h`/`+20h` + `cmp [r], e..` found none related). It is inlined (Clang) in its callers, including the
  leaderboard UI builders: a hook on the native does **not** cover them. Fallback for the leaderboard row names: insert the local
  player's `{id, model}` node into the UI manager table itself (`à vérifier`, needs the node allocator) or accept blank rows in solo.
- Port: replace the three record slots; answer `rs_player_info_local`'s model when the id is the sole local player's and the
  original returns 0. The first instruction is RIP-relative (`mov r8,[rip+...]`): a body hook needs relocation; slot patching avoids it.

## 2026-10-31: stage 0 probe (in `src/build/ps4-1.29/addr.h`)

Slots used by `src/features/throwdowns/probe.c` (log only): module `0xc1d06d8` (generic `0x2beba30`) and `0xc1d06f0` (fast
`0x2beba90`), segment DATA (RW). Disassembly: generic `(ctx, u64 **out, u32 **args)` (`rax = [rdx]; ecx = [rax]`; result
`rax = [rsi]; [rax] = rdi`), fast `(u32 *id, u64 *out)` (`ecx = [rdi]`; `[rsi] = rdi`). 32 bytes: generic `4c 8b 0d 99 28 a4 09
4d 85 c9 74 49 48 8b 02 45 8b 41 20 31 d2 31 ff 8b 08 89 c8 41 f7 f0 49 8b`, fast `4c 8b 0d 39 28 a4 09 4d 85 c9 74 43 8b 0f 45 8b
41 20 31 d2 31 ff 89 c8 41 f7 f0 49 8b 41 18 48` (RIP-relative `rs_ui_manager` load: fine for a slot, not for a body hook).

## 2026-11-04: offline host lookup implemented (A3) - not tested on console

`src/features/throwdowns/probe.c` (`throwdown_offline=1`): the generic / fast slot wrappers already present call the original, then
when it left 0 for a nonzero id on the client realm (TLS `[fs:0-1168]` guard `[fs:0-1160]`, realm dword `ADDR_CONTEXT_REALM_OFFSET`
== `0xbf0f9789`, plain loads), they write the local UIPlayerInfo handle (`local_player_info()` in `player_card.c`, the
`player_info_local` handle already used by the card; 0 when `local_player_card` is off). Output slot sizes: generic `**out`, fast `*out`
are u64, as the original stores. No new address. Decompile of the typed entry re-read 2026-11-04: bucket walk as above.
Deviation from ReSkate: no sole-player id check (the PC compares with the server participant id at player+0x48, whose PS4 field and
server context source are not located; native `rs_find_player_by_id` compares the client PlayerId `+232` / server `+104`, a
different domain). Offline there is one native player so any missed id is hers. Confidence: `probable` (behaviour unknown until the
console log shows `throwdown_offline: player_info id ...`). The typed entry `0x23f3ad0` is not wrapped (leaf with RIP-relative first
instruction): a VM call through the `0xc535bc8` table would bypass this.
