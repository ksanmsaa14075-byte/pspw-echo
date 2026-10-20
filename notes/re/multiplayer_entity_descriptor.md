# multiplayer: entity creation descriptor (`descriptor_init` / `descriptor_destroy`) — 1.29

- Reference: `addr::skater_entities::descriptor_init` PC `0x2e90d90` (`descriptor_init(desc, id, parent bus, matrix)`, 0x190 bytes, prefix
  `40 53 55 56 57 48 83 ec 28 49 8b c0`) and `descriptor_destroy` PC `0x4ca880` (`descriptor_destroy(desc + 0x10)`).
  ReSkate then sets `desc+0x38 = 255`, `desc[0x151] = 0`, `desc+0x158 = creation list`.
- Tool: IDA 9.4 MCP. Offset `addr.h` = IDA ea - `0x400000`.
- IDA note: `0x5f83d70` was not a function (code between data slots). I created the function `0x5f83d70..0x5f83ed8` (local analysis only; the
  bytes decode cleanly and end with `retn`) and renamed it. The earlier note in `multiplayer_entity_spawn.md` (`0x5f83dc0`) was a point in the
  middle of this function.

## Result

| Name (IDA) | IDA ea | `addr.h` offset | PC counterpart | Safe prologue bytes | Confidence |
|---|---|---|---|---|---|
| `rs_entity_descriptor_init` (was `sub_5F83D70`) | `0x5f83d70` | `0x5b83d70` | `descriptor_init` `0x2e90d90` | **7** (do not hook, only call) | `probable` |
| `rs_entity_descriptor_base_destroy` (`sub_129FF40`) | `0x129ff40` | `0xe9ff40` | `descriptor_destroy` `0x4ca880` | 17 | `probable` |

First 16 / 32 bytes:

- `rs_entity_descriptor_init` : `48 8b 79 20 48 89 f0 48 8d 35 b2 72 7a 04 c5 f8` ; 32: `48 8b 79 20 48 89 f0 48 8d 35 b2 72 7a 04 c5 f8 57 c0 c5 f0 57 c9 c5 fc 10 15 42 c3 6f 04 48 89`.
  Only 7 bytes (`mov rdi,[rcx+0x20]; mov rax,rsi`) before the first `lea rsi,[rip+..]`.
- `rs_entity_descriptor_base_destroy` : `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` ; 32: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 18 4c 8b 25 d8 5a fa 0a 48 89 fb 49 8b 04 24 48`; 17 bytes RIP-free.

## Signature (SysV)

```
// rdi = unused (type object; the function overwrites it), rsi = desc (returned in rax), rdx = value stored at desc+0x140 (0, ReSkate's "id"),
// rcx = parent bus (stored at desc+0x10; its +0x20 is the context stored at desc+0x20).
void* rs_entity_descriptor_init(void* unused, void* desc, u64 id_or_node, void* parent_bus);   // 0x5f83d70
// rdi = desc + 0x10
void  rs_entity_descriptor_base_destroy(void* desc_plus_0x10);                                  // 0x129ff40  (vtable off_BD17E08 slot 0 = sub_17C1160 calls it with desc+0x10)
```

The routine is also stored at slot `+0x08` of a descriptor "type object" vtable (`0xbfd7148`; thunk `sub_5F83EE0 -> sub_5F83010` is
unrelated: "run the descriptor on a bus"). **There is no matrix argument on PS4**: the function writes the identity (rows `A6800B0`/`A6800D0`
= `1 0 0 0 | 0 1 0 0 | 0 0 1 0 | 0 0 0 0`) at `desc+0x40` and `desc+0x60`; write the 64-byte transform there **after** the call (same row order as
the world matrix in the log: rotation rows, then position, w = 0).

## Field map (written by `rs_entity_descriptor_init`, same offsets as PC where compared)

| Offset | Value | PC |
|---|---|---|
| `+0x00` | vtable `off_BD17E08` (IDA `0xbd17e08`; slot0 dtor, slot1 delete, slot2 = clone `sub_17C6110`) | `0x14625b7f8` |
| `+0x10` | parent bus (rcx) | base ctor `0x1406cc5f0` stores it |
| `+0x18` | 0 | |
| `+0x20` | `[parent_bus + 0x20]` (context) | `[r8+0x20]` |
| `+0x28` | `[context + dword_C9FFBE8]` (u32) | |
| `+0x34` | 0 (byte), `+0x38` = `0xff` (u32) | `+0x38 = 255` set by ReSkate |
| `+0x40..+0x7f` | transform, default identity | matrix argument |
| `+0x98/+0xa0` | self-linked list head (`desc+0x98`) | |
| `+0xf0` | `qword_A72B030` (shared empty array) | |
| `+0x100`, `+0x108`, `+0x10a=1` | 0 / 0 / 1 | |
| `+0x140` | rdx | `id` |
| `+0x148..+0x168` | 0 (`+0x150` word, `+0x151` byte = 0, `+0x154` dword), `+0x158` = 0 (creation list) | same as PC |
| `+0x170` | `0xffffffff`, `+0x178` = 0 | `+0x170` |

Size: last write is `+0x178` (qword) -> `0x180` bytes; keep ReSkate's `0x190` aligned 16 buffer. `+0x38 = 0xff`, `+0x151 = 0` and
`+0x158 = 0` are already the init defaults (ReSkate sets them again; harmless).

## Evidence

Decompile of `rs_entity_create_core` stores the same vtable (`v112[0] = &off_BD17E08`) in its clone and reads `+0x140`, `+0x158`, `+0x178`,
`+0x10`; `sub_17C6110` (vtable slot 2) copies exactly `+0x10` base, `+0x140..+0x15f`, `+0x160..+0x16f`, `+0x170`, `+0x178`. The dtor chain
`sub_17C1160 -> sub_129FF40(desc+0x10)` mirrors PC `descriptor_destroy(desc+0x10)` (it releases the vector at `[base+0x110]`, the array at `[base+0xe0]` and the list at `base+0x88`, as seen in its decompile).

Other cloned initialisers with a similar shape exist (`0x604dfa0`, vtable `off_BFE3048`, a slot of the `0xbfe2a98` class; `0x8716207`):
different descriptor classes, not used by the skater path.

Confidence: `probable` (the init and the destructor are certain by the byte-level field map and the clone/dtor vtable; that this exact
class is the one the game uses for skaters is `probable` because `rs_entity_create_core` forces the clone vtable to `off_BD17E08` anyway).
