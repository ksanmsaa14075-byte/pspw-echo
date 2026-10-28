# Sender attribution for replayed events (player-id natives, graph tracking) - confidence `probable`

IDA `eboot_129.i64`, 2026-10-28. Offset = IDA - `0x400000`. SysV ABI. PC: `player_id_by_name` `0x854aa0` (`0b2f3855`), `player_id` `0x854b90` (`bc02374d`), `find_player_by_id` `0x8545d0` (`55dbc76a`), `find_player_by_name` `0x834d90`, `player_name` `0x820fe0` (`c4f60162`),
ReSkate `throwdown_lab.cpp` `injected_sender`, `note_sent`, `note_handled`, `executing_graph`, `handled_events`.

## What the native layer does on PS4 (all found, see `throwdowns_find_player_by_id.md`, `throwdowns_player_name.md`)

| PC | PS4 impl (IDA) | Offset | First 16 bytes | Signature |
|---|---|---|---|---|
| `player_id` | `0x258d820` `rs_player_id` | `0x218d820` | `55 48 89 e5 41 56 53 48 8b 07 31 db 48 85 c0 74` | `u32 f(PlayerRef** p)` |
| `player_id_by_name` | `0x258e080` `rs_player_id_by_name` | `0x218e080` | `55 48 89 e5 41 57 41 56 41 54 53 48 83 ec 10 4c` | `u32 f(String* name)` |
| `find_player_by_name` | `0x254df20` | `0x214df20` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` | `PlayerRef* f(PlayerRef* out, String* name)` |
| `find_player_by_id` | `0x258d8e0` (+ entries `0x2e58650`, `0x2e586f0`) | `0x218d8e0` | `55 48 89 e5 41 57 41 56 53 48 83 ec 18 4c 8b 3d` | `PlayerRef* f(PlayerRef* out, u32 id)` |
| `player_name` | `0x2525950` (+ `0x2d88bf0`, `0x2d88c00` jmp entries) | `0x2125950` | `55 48 89 e5 41 57 41 56 53 48 83 ec 18 4c 8b 3d` | `void f(PlayerRef** p, String* out)` |

- **Refinement for hooks**: `rs_player_id` and `rs_player_id_by_name` have **no code xref**; their address is stored as a module offset (`0x218d820`, `0x218e080`) at `record + 0x40` of the native records `0xc5a4e20` (`bc02374d`) and `0xc5a5130` (`0b2f3855`) (qword `[+0x40]`). The VM calls the implementation through that pointer, so a **single inline hook on the implementation is enough** (no generic/fast triple, unlike `find_player_by_id`/`player_name` which also have jmp entries). Offsets in the record (`0x218d820`) are relative to the module base.
- Same server vs client realm layouts as PC (`throwdowns_realm_constants.md`); server realm hash on PS4 is `0x98bdf455`, not PC's `0x98be5555`. The hook must test it where ReSkate tests the realm.

## How a handler learns its sender (not provable statically)

- The wrapper built by `rs_send_networked_event` carries `+0x48 = djb2(local client player name)` and is dispatched through vtable `+352` of the client net object; the server-side routing and the stamping of the sender EID in the payload happen **inside that dispatcher or after it** (not located). ReSkate's finding (the EID cannot be chosen by the injector, so the id natives must lie while the handler graph runs) is a runtime observation of the PC build; the PS4 build should behave the same because the graphs are the same data, but the handler graph hashes `0x4bc91cfd`, `0x48cf5628`, `0xa235ec09`, `0xad0980ba` are EBX data: **a 1.29 log is needed** to confirm them (hook the expression executor, log `resource+0x10` while handling each event).
- Needed in the plugin (all existing building blocks): (a) `executing_graph()` = `vm = executing expression; resource = [vm+0x38]; hash = [resource+0x10]` (valid on PS4, `throwdowns_realm_constants.md`; the plugin's expression hook provides `vm`); (b) the ordered queue `note_sent(event hash, sender)` at injection and `note_handled(graph)` when the handler graph returns (expression hook exit); (c) hooks on `rs_player_id` / `rs_player_id_by_name` (answer the injected sender id while an injected event's handler graph runs), plus `rs_find_player_by_id/name` and `rs_player_name` for virtual ids (UI rows, end screen).

## Verdict

Natives: found, `sûr` as functions, `probable` as the only ones graphs use for the sender. Mechanism: portable as is. Risk: handler graph hashes and whether the server resolves the sender through other natives (e.g. persona id, `player_persona_id` not found) - check with the T1/T2 logs.
