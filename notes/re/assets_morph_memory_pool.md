# DingoMorph render heap (morph_memory_pool)

Port of ReSkate `Extension/Assets/morph_memory_pool.cpp` (`addr::morph_memory_pool`, build 20260929).

## Addresses (1.29, module offset = IDA − 0x400000)

| Name | IDA | Module offset | Confidence |
|---|---|---|---|
| `rs_morph_heap_ctor` (ReSkate `constructor_rva` 0x01b21580) | 0x3916b50 | 0x3516b50 | sûr |
| `rs_morph_init` (ReSkate `morph_initializer` 0x01b0e460) | 0x38f0e50 | 0x34f0e50 | sûr |
| return of the 1st ctor call (pool `qword_CAB4FF0`, settings +0x34) | 0x38f119a | 0x34f119a | sûr |
| return of the 2nd ctor call (pool `qword_CAB1EE0`, settings +0x2C) | 0x38f11e2 | 0x34f11e2 | sûr |
| `rs_morph_pool_allocate` (ReSkate `pool_allocate` 0x01b238a0) | 0x39170c0 | — | probable |
| `rs_morph_upload` (sub_38F6F00, the crash's memcpy caller) | 0x38f6f00 | — | sûr |

First 16 bytes of `rs_morph_heap_ctor`: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec`
(32 bytes in `addr.h`). The hook displaces the first 20 (`push rbp` … `sub rsp,0x98`), no RIP-relative instruction.

## Proof

- `rs_morph_heap_ctor` copies the 32-byte descriptor at `rsi` to `this+0x10` (`vmovups ymm0,[rsi]` / `[rdi+10h]`), exactly like
  the PC constructor. Its only xrefs are the two calls in `rs_morph_init` (0x38f1195, 0x38f11dd).
- `rs_morph_init` builds the descriptor on the stack: `[rbp-78h]` backing allocator (`qword_CAB1F00`), `[rbp-70h]` = 0x10000
  (alignment), `[rbp-68h]` = `movsxd [settings+34h]` then `[settings+2Ch]` (capacity), byte `[rbp-60h]` = 1. Settings are
  `DingoMorphMemorySettings` (`rs_settings_lookup(..., &qword_CAB7338, ...)`, typeinfo `qword_C5E2B70`, string at 0xa5b3890).
  Field order in the typeinfo: TempHeapArenaSize, TempHeapArenaExtendSize, PermHeapArenaSize, PermHeapArenaExtendSize,
  TempRenderMemoryPoolExtendSize, PermRenderMemoryPoolExtendSize (offsets of each field not read).
- `rs_morph_init` is called from the message handler sub_391ECD0 (engine init), not from a static initializer: the plugin's
  hook is in place first.
- `rs_morph_pool_allocate` (vtable `off_BE902E8` slot 2; this database stores vtable entries without the 0x400000 base, add
  it): TLSF alloc in the current heaps (sub_77B2740); on failure it creates a new heap named "DingoMorphMemoryPool" of
  `this+0x20` bytes (= descriptor capacity) through `qword_CD39780` vtable +104 / +136, registers it (sub_77B12F0) and
  retries. A request larger than the capacity does not fit any heap.
- `rs_morph_upload` allocates `(a4-a3+0xFFFF)&~0xFFFF` from `qword_CAB4FF0` (or `qword_CAB1EE0` when byte `a2+28` is set)
  and copies `a4-a3` bytes. The 27 MB SmokeyBundle chunk crashed there at the buffer base + 16 MiB (lu dans le log,
  2026-11-22): the heap capacity was 16 MiB.

## Fix

`src/features/assets/morph_pool.c` hooks `rs_morph_heap_ctor`; for the two known callers and a descriptor of the expected
shape (backing ≠ 0, alignment 0x10000, flag 1, 0 < capacity < new), it passes a copy with a larger capacity. ReSkate uses
256 MiB; the PS4 build uses 64 MiB (a new heap of that size is created when the current ones are full, the console has less
memory than a PC). The merge's chunk cap (`src/modmerge/vfs/merge.cpp`) follows the same value.

Not tested on the console yet.
