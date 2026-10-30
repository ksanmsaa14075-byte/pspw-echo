# Overlay on a late-loaded plugin (PS5): display buffers from the swap chain and the flip (1.29) — confidence `validé console` (PS5, NexHEN, 2026-10-30)

## Problem

On a PS5 (NexHEN, PS4 prx plugins), the plugin is loaded once the game already runs, on its start screen: the run of
2026-10-30 logs client state 13 on the splash 0.4 s after the plugin's init, against ~56 s on a PS4 with GoldHEN
(`runtime_client_tick.md`). `sceVideoOutRegisterBuffers` fires once at boot (`overlay_00_plan.md`), so `voreg_hook` never sees it:
no handle, no buffers. The overlay thread gave up ("no RegisterBuffers call seen"), while `pad.c` still took the pad on L3+R3:
the skater stopped and nothing was drawn. This is the "menu does not draw on PS5" report.

## What does not work on PS5

- `sceKernelGetModuleList` lists the game's 6 modules only (`eboot.bin`, `libSceFios2`, `libc`, `libSceNpToolkit2`,
  `libSceNpCppWebApi`, `orbiskate`); `Engine.Render.Core2.PlatformPs4.prx` is not among them.
- The eboot's GPU imports resolve into `libSceGnmDriverForNeoMode.sprx` (handle 56, found with `sceKernelGetModuleInfoFromAddr` on the
  eboot's GOT values). `sceKernelDlsym` on it returns `0x80020003` for every name tried, `sceGnmSubmitAndFlipCommandBuffers(ForWorkload)`,
  `sceGnmSubmitDone`, `sceGnmFlushGarlic` included. `LoadStartModule("libSceGnmDriver.sprx")` returns `0x80020002`.
- The flip's submit (`0x47fd77`, `call 0x9eae620`) is a call into Gnm code linked into the eboot, not an import stub. Its single command
  buffer is built in the flip (`0x9ea3f80` / `0x9ea8700` / `0x9ea93e0` on `[swapchain+0x470+idx*8]`, size `[+0x468]`) and holds only the
  flip: its colour targets are not the display buffers.

## The flip (disassembled from a PS5 console dump of the eboot's code, 2026-10-30)

`sub_47FC50(rdi = swap chain, rsi = presented render target object)`, prologue `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 58`.

| item | value | proof |
|---|---|---|
| frame counter | `[swapchain+0x458]` (u64) | `mov rax, [rbx+0x458]; mov ecx, [rbx+0x14]; div rcx` at entry, `inc qword [rbx+0x458]` at the end |
| shown buffer | counter % `[swapchain+0x14]` | the remainder (`r12`) is pushed as the submit's buffer index and stored at `+0xa4` |
| video-out handle | `[swapchain+0x44c]` | pushed as the submit's handle (`render_fps60.md` already had it) |
| flip mode | `[+0xa9] ? 2 : ...` | `0x47fd20`, as in `render_fps60.md` |

PS5 values: handle `0x4e100300`, 3 buffers, `+0x0c` = 3840 and `+0x10` = 2160 (display size, see below),
`+0x1c` = 59.94 (float). The presented objects are distinct per buffer and stable (120 flips, 0 changes). The swap chain holds three
pointers at `+0x80/+0x88/+0x90`, `0x1f0` apart.

## Display size and buffer count — confidence `sûr` (IDA, eboot_129.i64)

The swap chain constructor `sub_4B2690` (renamed `rs_swapchain_ctor`, the only function storing the vtable `qword_BC036A8` that
writes the fields): `*(u64 *)(sc + 0x0c) = SceVideoOutResolutionStatus.{fullWidth, fullHeight}` (from
`sceVideoOutGetResolutionStatus` on the handle it stores at `+0x44c`) when `[sc+0x0c]` or `[sc+0x10]` is outside 1..16384:
`+0x0c` is the width, `+0x10` the height. The same function sizes the flip command buffers `"gfxFlipDcb"` as
`[sc+0x468] (296) * [sc+0x14]`: `+0x14` is the buffer count. It also zeroes `+0x458` (the flip's frame counter).

## Recovery (`late_buffers`, `overlay.c`)

1. The overlay thread sees the client a second after init with no `RegisterBuffers` call: late load.
2. Swap chain through `ADDR_RENDER_DEVICE` / `+0xb48`, vtable checked: handle, count, size.
3. Detour on the flip (prologue checked) records the presented object per buffer index for 120 flips, then only passes through.
4. A Gnm render target (opengnm `GnmRenderTarget`, 0x40 bytes) is searched in those objects and one pointer level below, then in the
   swap chain: display tile mode, 8888 or 2_10_10_10, pitch covering the width, size field equal to the swap chain's (or empty).
5. Used only if each buffer has its own base, all share one description, the format is drawable and the memory is CPU-mapped. Then
   `g_buffers`, `g_attr`, `g_vo_handle` are filled as `voreg_hook` would, and the existing flip-event path draws.

Console tests 2026-10-30 (PS5, NexHEN, 4K TV): the panel is drawn and works, with the development build and with this clean build.

## Not fixed here

Startup on a late load sometimes crashes (two runs of about ten, `Job4`, at +0.5 s): plugin patches are written while the game's job
threads run the code. Every run also logs a handled SIGSEGV at +0.6 s at the address right after the `trace_export` stubs.
`trace_export=0` was used for the last tests. Separate issue.
