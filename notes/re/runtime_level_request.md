# runtime: local level request, LevelDescription, string_assign, level registry

Goal: PS4 equivalents of what `queue_menu_bam()` / `submit_local()` (`reference/ReSkate/Runtime/level_requests.cpp`) call to start
`DingoLevel_Root` + `BAM_LevelRoot` instead of the session-failure screen (see `runtime_menu_session_failure.md`).

PC references (`addr = game::build::v20260929`), disassembled from the reference `Skate.exe` with `objdump`:
`runtime::local_level_request` `0x2e72bb0`, `runtime::level_description_init` `0x5c6dcd0`, `runtime::level_description_destroy` `0x50ddf0`,
`engine::string_assign` `0x1587620`, `runtime::hosted_level_selector` `0x2f60fe0`, `world_model::level_registry` `0x777c9a8`,
`engine::client_vtable` `0x60842c0`, `runtime::context_message_bus_offset` `0x7482e18`.

Found on 2026-10-10, read-only (Ghidra MCP + `input/eboot.bin`). Ghidra addresses (image base `0x1000000`).

## Stable clue: the two level-request message type hashes

PC `local_level_request` allocates one of two messages; their constructors (`0x145c4a900`, `0x145c4a950`) pass
`(category 0xa23a0e7c, type 0xbf585a6d)` (0x50 bytes, hosted) and `(0xa23a0e7c, 0x70eaacfe)` (0x58 bytes, not hosted) to the message base
constructor. On PS4 the constructors are inlined and the `(category, type, 0xff, 0)` pair is a 16-byte rodata record copied into
`msg+0x08`. Byte search of `7c 0e 3a a2 6d 5a 58 bf` / `7c 0e 3a a2 fe ac ea 70` in `input/eboot.bin`, then xrefs:
records `0x0af6f680` (bf585a6d) and `0x0af6f670` (70eaacfe) are both read only by `FUN_06764290`.

## rs_local_level_request — `0x06764290` — confidence `sûr`

32 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 50 48 89 fb 48 8b 7e 10 41 89 cc 49 89 d5 49 89 f7 e8 dd`

Same body as PC `0x142e72bb0` (decompile):
```c
void rs_local_level_request(client, desc, p3, p4) {          // PC (client, desc, p3, p4) too
  if (!rs_hosted_level_selector(desc->asset /* +0x10 */)) {
    m = alloc(0x58, 0x10);  m[1..2] = record 0x0af6f670 (0x70eaacfe);  m->vtable = 0x0c7c3978;
    <inlined LevelDescription init at m+0x18>;  rs_level_description_copy(m+0x18, desc);
    m[10] = p3;  *(int *)(m+9) = p4;                           // PC: [rdi+0x50]=r8, [rdi+0x48]=r9d
  } else {
    m = alloc(0x50, 0x10);  m[1..2] = record 0x0af6f680 (0xbf585a6d);  m->vtable = 0x0c7c3a68;
    <inlined LevelDescription init at m+0x18>;  *(u16 *)(m+0x48) = 0; m[0x4a] = 1;
    rs_level_description_copy(m+0x18, desc);  *(u16 *)(m+0x45) = 0;  m[0x48] = 0;
    m[0x49] = FUN_069215e0(desc->asset);                      // PC 0x142f60f30
  }
  ctx = *(client + 8);  bus = *(u32 *)0x0d10cc58;              // PC context_message_bus_offset 0x7482e18
  FUN_026af1c0(0, (ctx[bus + 0x38] ? ctx + bus : 0) + 0x20, m); // post (PC 0x1418d9690, PC arg order differs)
}
```
- Same allocation sizes (0x50 / 0x58), same field writes (`+0x45`, `+0x48`, `+0x49`, `+0x4a`, `+0x50`), same branch sense.
- Called only through two vtables (DATA xrefs `0x0c56f7a8`, `0x0c7b19e8`), both at **slot +0x78** (address points `0x0c56f730`,
  `0x0c7b1970`, written by the constructors/destructors `FUN_02ab5070`/`FUN_02ab65a0` and `FUN_0675cf40`/`FUN_0675ebb0`).
  PC has the same pair: `0x60842c0` (= `engine::client_vtable`) and `0x63df208` (derived: overrides slots 0, 4, 12, 20, 29, 32, 38, 39),
  both with `local_level_request` at **+0x70**. PS4 is +0x78 because the Itanium ABI has two destructor slots (MSVC one):
  PC slot `k ≥ 1` = PS4 slot `k + 1`. Checked on slot PC 12 / PS4 +0x68: `0x0c7b1970` points to `FUN_06763e60` (next to
  `rs_local_level_request`, derived override), `0x0c56f730` does not (base).
- **`engine::client_vtable` on PS4 = `0x0c56f730`: `probable`.** It is the base of the pair, like PC `0x60842c0`. To confirm on the console
  by reading the vtable of the live client object (ReSkate checks `*client == client_vtable`).
- ReSkate's check `client_vtable + 0x70 == local_level_request` becomes `+0x78` on PS4.

## LevelDescription init — **inlined on PS4**, no standalone function found — confidence `sûr` (layout)

PC `0x145c6dcd0`: `[+0] = empty_array()`, `[+8], [+0x10], [+0x18], [+0x20] = &empty_string (0x1472fe704)`, `[+0x28] = 0`.
PS4, inlined twice in `rs_local_level_request` (desc at `m+0x18`):
`[+0] = 0x0b010ce0` (empty array sentinel, rodata, zero header), `[+8]..[+0x20] = 0x0d0aee48` (empty string sentinel), `[+0x28] = 0`.
Same layout as ReSkate's `Description` (0x30 bytes: start `+8`, asset `+0x10`, lm_start `+0x18`, lm_level `+0x20`, flag `+0x2c`).
The plugin can reproduce the init with these two sentinel addresses. `0x0d0aee48` is also the sentinel tested by `rs_string_assign` and
`rs_level_description_destroy`, and `0x0b010ce0` the one tested by `rs_level_description_destroy` for the array.

## rs_level_description_destroy — `0x02abf300` — confidence `sûr`

32 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 28 4c 8b 3d e8 bc f5 09 4c 8d 2d 29 fb 5e 0a 48`

Found as slot 1 of the bf585a6d message vtable `0x0c7c3a68` (raw disassembly at `0x068a8c50`: `add rdi, 0x18; jmp 0x2abf300`, i.e. the message
destructor destroys its description at `+0x18`). Body = PC `0x14050ddf0`: frees the strings at `+0x20, +0x18, +0x10, +8` (skipping the
`0x0d0aee48` sentinel), then, unless `[+0] == 0x0b010ce0`, walks the `[+0]` array of 16-byte pairs (count at `-4`, `& 0x7fffffff`) and frees it.

## rs_level_description_copy — `0x02abe850` — confidence `sûr`

Copy-assign used by both message branches (PC `0x14050e420`): array at `+0`, then `rs_string_assign` on `+8, +0x10, +0x18, +0x20` with
`strlen`, then `+0x28` (8 bytes, holds the flag at `+0x2c`).

## rs_string_assign — `0x02258130` — confidence `sûr`

32 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 18 48 8b 05 b8 2e 7c 0a 41 89 d4 49 89 f6 48 89`

`(string *dst, const char *src, uint32 len)`, same as PC `0x141587620`: returns early when `strncmp(dst, src, len) == 0 && dst[len] == 0`;
frees the old buffer unless it is the `0x0d0aee48` sentinel; `len == 0` → sentinel; else allocates `len + 1` (align 4), `memcpy`, NUL.
Called 4× by `rs_level_description_copy` with `(field, s, strlen(s))`, the exact use ReSkate makes.

## rs_hosted_level_selector — `0x06921490` and the level registry — confidence `sûr`

32 bytes: `80 3d e9 51 9f 06 00 b0 01 0f 85 31 01 00 00 55 48 89 e5 41 56 53 48 8b 0d 9b 76 bb 06 48 8b 41`

Same as PC `0x142f60fe0`: `if (byte 0x0d316680) return 1;` (PC `0x1475d0bf8`), then walks the level registry for the asset name.
**`world_model::level_registry` on PS4 = pointer at `0x0d4d8b48`** (PC `0x14777c9a8`): the function reads `[[0x0d4d8b48] + 0x20 .. + 0x28]`,
an array of metadata pointers, and compares `metadata + 0x48` (asset name, case-insensitive table `0x0cdf3950`) with the asset, exactly
the layout ReSkate reads (`world_model.cpp`: `+0x20/+0x28` array, `metadata + 0x48` name). `metadata + 0x50` is then an array of
sub-entries matched on the asset extension. Other ReSkate metadata fields (`+0x20` start points of `0x18` bytes, `+0x68` flag) are
**not checked** on PS4.

## Other values seen

| PC | PS4 | Confidence |
|---|---|---|
| `0x142f60f30` (flag `+0x49`) | `FUN_069215e0` | `probable` |
| message post `0x1418d9690` | `FUN_026af1c0` (`(0, bus + 0x20, msg)`) | `probable` |
| `runtime::context_message_bus_offset` `0x7482e18` | u32 at `0x0d10cc58` | `probable` |
| empty string `0x1472fe704` | `0x0d0aee48` | `sûr` |
| hosted override byte `0x1475d0bf8` | `0x0d316680` | `sûr` |

Ghidra renames: `rs_local_level_request`, `rs_level_description_destroy`, `rs_level_description_copy`, `rs_string_assign`,
`rs_hosted_level_selector` (decompiler comments with the `addr::` entry).

## Not done / still needed for `queue_menu_bam`

- The client object pointer: ReSkate takes it in the client tick hook (`runtime::client_tick` PC `0x2e77190`, vtable slot not among
  the first 40). PS4 client tick not located.
- `loading_screen::prepare` (PC, before the request) not looked at.
- The PC `request_context` / `can_load` checks (`client_context.cpp`: context type hash `0xbf0f9789`, bus `+0x38` active, `+0x28` queue,
  `level_description_layout` `0x83a2180`, game server / controller vtables) not mapped.
