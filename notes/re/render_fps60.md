# 60 fps: the swap chain flip rate (1.29) — confidence `probable`

No ReSkate counterpart (the PC build has no frame cap of this kind). IDA `eboot_129.i64`, 2026-10-23. Module offset = IDA − `0x400000`.
`src/features/render/fps60.c`, config key `fps60` (**off by default**), toggle "60 fps" in the menu's SETTINGS page (DISPLAY card).

## Chain

| item | IDA | module offset (`addr.h`) | proof |
|---|---|---|---|
| `rs_swapchain_set_vsync(this, u8 immediate, u8 n)` | `0x4b3040` (no function defined in the base, named only) | site `swapchain_set_vsync` `0xb3040`, 31 bytes | slot 3 (`+0x18`) of the vtable `0xbc036a8`; stores `sil` at `+0xa9`, `dl` at `+0xaa`, then `rate = (u8)(n-1) < 3 ? n : 0` and `jmp sceVideoOutSetFlipRate(handle [+0x44c], rate)` |
| SwapChain vtable | `0xbc036a8` | `ADDR_SWAPCHAIN_VTABLE` `0xb8036a8` | written first by the SwapChain constructor `sub_4B2690` (`lea rax, qword_BC036A8; mov [rbx], rax`), which also does `sceVideoOutOpen` → `[+0x44c]` and `sceVideoOutSetFlipRate(handle, 0)`; allocated with the name `"SwapChain"` in `sub_4832A0`/`sub_483310` |
| render device global | `qword_CD38E48` (`rs_render_device`) | `ADDR_RENDER_DEVICE` `0xc938e48` | `sub_78FE960`: `sub_78607A0(qword_CD38E48)`; set in `sub_785FC20` (`mov cs:qword_CD38E48, rbx`) |
| device `+0xb48` = swap chain | | `ADDR_RENDER_DEVICE_SWAPCHAIN` | `rs_render_device_init` (`0x78607a0`, `rbx = rdi`): `lea rdx, [rbx+0B48h]` as the out pointer of the swap-chain creation, then `mov rdi, [rbx+0B48h]; call [r8+18h]` (set_vsync) |

The caller (`0x7862304`, the same block again in `sub_78631F0` at `0x7863ee7`) reads the display settings at `[device+0x1740]`:
`+0x119` = VsyncEnable (bool), `+0xbc` = PresentInterval (int; BaseDisplaySettings field 12, record `0xc0b6570` hash
`0xa2632272` offset `0xbc`; field 18 hash `0x20000ac2fcd9` offset `0x119` is VsyncEnable, low hash equal to GameRenderSettings.VsyncEnable).
VsyncEnable and PresentInterval `p ≠ 0` → `set_vsync(0, |p| - 1)`. So `p = 1` → rate 0 (60 Hz), `p = 2` → rate 1 (30 Hz).
The constructor opens the port at rate 0: the 30 Hz comes from this call (PresentInterval 2 in the game data — deduced, not read on console).

The actual flips (`sub_47FC50` → `sceGnmSubmitAndFlipCommandBuffersForWorkload`) use flip mode `[+0xa9] ? 2 : (margins ? 3/6 : 1)`, i.e. VSYNC: the flip rate is the only cap found.

## Patch

`swapchain_set_vsync + 0x1f` (IDA `0x4b305f`): `0f 42 f1` (`cmovb esi, ecx`) → `90 90 90`: `esi` stays 0, every later set_vsync asks for 60 Hz.
The site check covers the 31 bytes before it (they do not change); the 3 bytes are checked on their own before each write.
Because the swap chain is set up long before the plugin's first client tick, `fps60_tick` (client tick, game thread, every
maintenance tick, only when the switch changed) also calls `sceVideoOutSetFlipRate(handle, 0)` on the live swap chain
(found through the global, its vtable checked). Off: original bytes back and the rate the game asked (`[+0xaa]` through the same mapping).

## Open points

- Not tested on console. Whether the GPU holds 60 (skate. was shipped capped at 30 on PS4) is unknown: frames that miss a vblank wait for the next.
- The simulation: SimulationTimeSettings ForceSimRate / MaxSimFps (`skater_api.md`) are shown in the SKATER page. If the PS4 data sets
  the simulation rate to 30, the game logic stays at 30 steps a second whatever the flip rate. Not changed here.
- The code bytes are written from the game thread while the render thread may run; set_vsync only runs when the display is (re)configured.
