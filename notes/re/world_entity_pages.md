# world: entity page allocator (EntityBus snapshot pages)

- Function: `rs_entity_page_alloc` — IDA `0x88D4ED0`, module offset **`0x84d4ed0`** (eboot 1.29)
- ReSkate reference: `addr::world_pool_usage::entity_page_allocator_rva` (PC `0x048bd000`), with the page layout of
  `addr::entity_pages` (`Engine/Game/Build/20260929/entity_pages.h`).
- First 16 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 50 44 0f`
- Confidence: **sûr** (same body as PC, bytes and offsets read in IDA 2026-12-13); not hooked on console yet.

## What it does

`void rs_entity_page_alloc(owner, const uint8_t *index)` (System V: `rdi` owner, `rsi` index):

```
movzx r15d, byte [rsi]            ; index
mov   rsi, [rdi+40h]              ; allocator
call  sub_88EB670(owner, allocator, index)  -> snapshot (0x450 bytes, zeroed)
mov   [rbx+r15*8+60h], rax        ; owner+0x60+index*8 = snapshot
cmp   byte [rbx+0A0h], 0          ; eager pages?
...   loop r15 = 0 .. 0x7f: page = rs_allocate(0x2000) (or one from the free list at owner+0x6D0), memset 0x2000,
      [snapshot + r15*8] = page
mov   dword [r14+444h], -1
mov   byte  [r14+448h], 1
```

A snapshot holds 128 page pointers at `+0x000 .. +0x3f8`; each page is 0x2000 bytes = 1024 eight-byte entries. Entity slot
`n` is entry `n & 1023` of page `n >> 10`: **131 072 slots**. `sub_88EB670` puts a 0x430-byte bookkeeping block at
`snapshot+0x400` (`v6[128]`) and another at `+0x418`: slot 131 072 indexes "page" 128, which is that bookkeeping block,
exactly the PC overflow ReSkate describes ("Slot 131072 formerly indexed pointer 128, overwriting snapshot bookkeeping").

## Evidence

- Byte search for `mov dword [reg+444h], -1` over the code segment: 16 sites, in pairs (allocator, snapshot builder).
  Page sizes in the allocators: `0x400`, `0x800` and `0x2000`. Only `sub_88D4ED0` has 0x2000 pages **and** the owner mutex at
  `+0x6D0` (`lea r12, [rbx+6D0h]`), the PS4 shape of PC `0x1448bd000` (`lea rbx, [rcx+0x720]`, `mov ecx, 0x2000`,
  `cmp rsi, 0x80`; PS4 owner offsets are PC − 0x50 throughout, as for the 0x400-page pair `+0x3D0` / PC `+0x420`).
- The other 0x2000-page allocators (`sub_95CBAC0`, `sub_96986C0`, `sub_96A2060`, mutex at `+0x3D0`) match PC
  `0x144eeb14e` (`lea rbx, [rcx+0x420]`), which ReSkate does not measure.
- No direct code or data xref to `0x88D4ED0` (called through a pointer), so it is hooked by its body.

## Use

`src/features/world/pool_usage.c` (cfg `pool_usage`): the hook records each snapshot (`owner+0x60+index*8` after the
original), the client tick reads once a second the highest non-zero entry, top page down, as ReSkate's
`world_pool_usage.cpp` does. Read-only. The PC fix (`entity_pages.h`, 434 instruction patches) is not ported.
