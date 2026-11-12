# render_stretch — view aspect writes (stretched resolution)

Game version 1.29. Module offset = IDA − 0x400000. Confidence: **probable** (static reading only, not tested on console).
There is no ReSkate equivalent: the PC project has no stretched-resolution option. This is an OrbiSkate addition.

## The field

- Every render view keeps its aspect ratio as a float at `view+0x158`, and an FOV factor at `view+0x15c`.
- Consumers read `view+0x158` and fall back to a constant when it is ≤ 0:
  - frustum builder `sub_5F6C530` (IDA 0x5f6c582: `vmovss xmm1,[r14+158h]`, default `dword_A685978` = 1.3333);
  - `sub_5F6AF90` (0x5f6b40c);
  - `sub_5F66E10` (0x5f68211, 0x5f68287).
- The value comes from the global viewport object (`off_C73E108` → `qword_C971DA8`, vtable set at runtime): `vtable+0x18(obj, out)`
  fills 0x14 bytes. `out+0x10` is the aspect and `out+0xc` the FOV factor; `vshufps 0xe1` swaps them before the 8-byte store.

## Writers (the only two stores of `[reg+158h]` from that struct)

| site (addr.h `ADDR_SITES`) | IDA | offset | length | bytes |
|---|---|---|---|---|
| `view_aspect_ctor` (in `rs_view_ctor`) | 0x5f6a92b | 0x5b6a92b | 21 | `c5 fb 10 85 54 ff ff ff c5 f8 c6 c0 e1 c5 f8 13 83 58 01 00 00` |
| `view_aspect_refresh` (in `rs_view_aspect_refresh`, ex `sub_5F622C0`) | 0x5f625ba | 0x5b625ba | 19 | `c5 fb 10 45 bc c5 f8 c6 c0 e1 c4 c1 78 13 86 58 01 00 00` |

- Each run is `vmovsd xmm0,[rbp-X]; vshufps xmm0,xmm0,xmm0,0E1h; vmovlps [view+158h],xmm0`, with no RIP-relative operand.
- No xref lands inside either run (checked over every instruction start in IDA).
- After the ctor site come `mov byte [rbx+1B4h],0`, `vmovups`, `mov` and `call rs_allocate`: no flag read.
- After the refresh site comes `cmp r12,[rbx+10h]` then `jz`: the flags are set again first.
- `rs_view_aspect_refresh` has no direct caller (virtual). It loops over the views only when a djb2 hash of the display settings
  string changes, or when its argument forces it. The ctor runs per new view. An aspect change therefore shows at the next map load.

## Patch (`src/features/render/stretch.c`)

- Each run becomes `jmp [rip+0]; dq stub` followed by NOPs.
- The stub replays the three instructions. When `rs_stretch_aspect` ≠ 0, it inserts that value into lane 0 of xmm0 before the
  store (`vinsertps $0`), so the FOV factor at +0x15c is unchanged. It then jumps back right after the run.
- Bytes are checked through `checked_site` and `apply_patch`; on a mismatch nothing is patched.

## Open points

- Whether UI or 2D views also read `view+0x158` (if they do, the UI would be stretched too): to check on console.
- The status `validé console` waits for the user's test.
