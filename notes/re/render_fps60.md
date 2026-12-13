# 60 fps: the swap chain flip rate (1.29) — confidence `probable`

> **Retired 2026-10-25.** The plugin's own 60 fps patch (flip-rate NOP, `sceVideoOutSetFlipRate`, DRS writes, `fps60` /
> `fps60_tear` keys) no longer runs: 60 fps now comes from Pooka's optimized `initfs_Gen4b`, installed through the GoldHEN
> AFR plugin (see the README). That initfs disables the replay editor, which crashes and locks the game at 30 fps.
> `src/features/render/fps60.c` keeps only the render-scale slider. Everything below is the historical record of the
> reverse-engineering, kept for when the initfs route is revisited.

No ReSkate counterpart (the PC build has no frame cap of this kind). IDA `eboot_129.i64`, 2026-10-23. Module offset = IDA − `0x400000`.
Historical: the plugin's `fps60` key (off by default) and its "60 fps" toggle in the menu's SETTINGS page (DISPLAY card), both removed.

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

## Making 60 hold: the game's own 60 fps settings (fps60 key, `engine_settings.c`) — retired

The tier data baked in the eboot (strings `target_30_present` / `target_60_present` / `target_60_sim`,
`resolution_scaling_off`, `resolution_scale_0_5_to_0_66_30_fps`, the PS4 preset `Default Settings PS4` uses
`target_30_present` and `resolution_scaling_off`) drives named settings such as `RenderDevice.PresentInterval`,
`Render.DynamicResolutionScaleEnable`, `Render.DynamicResolutionScaleTargetTime`, `SimulationTime.ForceSimRate`,
`SimulationTime.MaxSimFps` (string pool `0xa53e3c0..`). With fps60 on, the plugin writes those fields itself (engine
settings table, key `fps60`, the game's value put back when off):

| Field | value | record IDA | `addr.h` site | proof |
|---|---|---|---|---|
| GameRenderSettings.DynamicResolutionScaleEnable (index 35) | 1 | `0xc0b8818` | `setting_drs_enable` `0xbcb8818` | hash `0x2000f9e0de88`, offset `0x1b1`, bool type |
| GameRenderSettings.DynamicResolutionScaleMin (index 36) | 0.5 | `0xc0b8830` | `setting_drs_min` `0xbcb8830` | hash `0x42a2d827`, offset `0x188`, float type |
| GameRenderSettings.DynamicResolutionScaleTargetTime (index 37) | 16.0 | `0xc0b8848` | `setting_drs_target_time` `0xbcb8848` | hash `0x9b1177ab`, offset `0x114`, float type |
| SimulationTime.MaxSimFps (key `fps60_sim`, with fps60 only) | 60.0 | see `skater_api.md` | `setting_sim_max_fps` | |

- GameRenderSettings: TypeInfo `0xcd650e0` (`rs_GameRenderSettings_type`, `ADDR_GAME_RENDER_SETTINGS_TYPE` `0xc9650e0`),
  TypeInfoData `0xc7339a0` (size `0x200`, 172 fields, records at `0xc0b84d0`), static init `sub_7B81B20` (class name at
  `0x7b83fbc`, field names `"DynamicResolutionScaleEnable"` index `0x23` at `0x7b84a21`, `"DynamicResolutionScaleMin"`
  `0x24`, `"DynamicResolutionScaleTargetTime"` `0x25` at `0x7b84ab9`). Record 0 is `Enable` (hash `0xc8b48fa3`, as in every class).
  Looked up through `rs_settings_lookup` (`0x549f4c`, cache `qword_C80E308`).
- Readers: `sub_79049E0` (only caller `sub_7921850`, the world renderer's per-view setup) reads `+0x164` (ResolutionScale),
  `+0x188` (lower bound), `+0x190` (ResolutionScaleMin, `<= 0` → scale × const) into the view, tests `+0x1b1` at `0x7906641`
  (then a platform flag: `[vtbl+0x98 of qword_CD39780]()+0x57`), and on every pass rewrites the resolution regulator
  (`[r13+0x1480]`, created once with vtable `0xc0adb20`, defaults 16.6 / 33.3) with `+0x114` at `+0xc`: the settings are
  read live, not latched at boot.
- 16 ms leaves ~0.6 ms under one 60 Hz vblank (the regulator's own default is 16.6). 0.5 as the game's
  `resolution_scale_0_5_to_1`.
- Console test 2026-10-23 (log): PS4 values found DRS enable already 1 (not logged: unchanged), target 33.0, min 0.0,
  MaxSimFps 30.0, ForceSimRate 30. With all of it: tester reports a 31-32 fps ceiling. The 60 Hz simulation is now its own
  switch (`fps60_sim`, off) to see whether the CPU is the limit; the overlay logs the measured flip rate.

ReSkate's PC `engine_tweaks` (`Extension/Settings/engine_tweaks.cpp`): not ported. `main_sleep` is the Win32 waitable timer;
`dirty_skip`: no function with the section layout (`+0x128/+0x130` list, `0x3ffff` mask) under `0x200` bytes in the
eboot (scan 2026-10-23: inlined by Clang or changed); `mesh_tree`, `job_wake`, `gi` are off by default in ReSkate.
`EnlightenRuntimeSettings` (TypeInfo `0xcf1de48`, TypeInfoData `0xc7e6bf0`, `MaxPerFrameSolveTime` index 13 offset `0x44`)
would be the setting-side GI cap, but the only `+0x44` reader found (`sub_9278C70`) reads another object: not used.

## Exactly 30: vblank quantisation, and the two levers (2026-10-23)

Console log with fps60 (overlay flip counter): 30.0 flips a second, flat, with and without `fps60_sim`. The flip-queue
wait before each flip (`sub_4B3090`, called by the flip `sub_47FC50` at `0x47fd1b`) only loops while
`numFlipPending > [swapchain+0x14]`, and `+0x14` is the buffer count (`sub_47FC50`: buffer = frame `% [+0x14]`): it is not
a 30 cap. No other caller of `sceVideoOutSetFlipRate` (`0x4b2702` constructor, `0x4b3062` set_vsync), and `PresentInterval`
(`+0xbc` of the display settings) is read only by the two set_vsync callers. Deduced, not proven: each frame takes
between 16.7 and 33 ms, so with a vblank flip it is shown every second vblank, exactly 30.

- `fps60_tear` (off): the swap chain's immediate byte `+0xa9` (`ADDR_SWAPCHAIN_IMMEDIATE`) held at 1. The flip reads it at
  `0x47fd20`: `cmp byte [rbx+0xa9], 0; mov eax, 2; jnz` → flip mode 2 instead of 1 (`sceGnmSubmitAndFlipCommandBuffersForWorkload`
  argument 9). Off writes 0 back (the game's set_vsync callers pass 0).
- Render scale (menu slider, session only): GameRenderSettings.ResolutionScale, index 33, record IDA `0xc0b87e8`
  (`setting_resolution_scale` `0xbcb87e8`), hash `0x2000177ddfae`, offset `0x164`, float, read in `sub_79049E0` (`[rax+164h]`).

## The real 30 cap: the game loop's simulation rate (2026-10-23) — confidence `probable`

Console log: still 30.0 flips a second with `fps60_tear` on (`fps60 tearing on` logged): the frames are paced by the game.
`rs_game_loop_init` (`sub_84E6170`, string `"Initializing GameLoop..."`) reads `SimulationTime.ForceSimRate` once
(`0x84e6324 mov r15d, [rax+34h]`) and passes it to the game loop factory (vtable +0x148 = `sub_549170`, object 0x898
bytes): the loop runs at that rate (30 in the PS4 data) and the plugin's later write of the setting is never read again.

| item | IDA | `addr.h` | proof |
|---|---|---|---|
| `rs_game_loop` global | `qword_C80E1B8` | `ADDR_GAME_LOOP` `0xc40e1b8` | `rs_game_loop_ctor` (`sub_5492F0`, `rbx = rdi`) ends with `mov cs:qword_C80E1B8, rbx` (`0x549934`) |
| game loop vtable | `0xbc056d0` | `ADDR_GAME_LOOP_VTABLE` `0xb8056d0` | written by the factory `sub_549170` after the base constructor (base vtable `0xbc05258`) |
| `rs_game_loop_set_sim_rate(loop, rate)` | `0x54d170` | site `game_loop_set_sim_rate` `0x14d170` | slot 36 of both vtables; `cmp [rdi+4Ch], esi; jz ret; mov [rdi+4Ch], esi`, writes ForceSimRate (`[settings+34h]`), the timer `[rdi+7E0h]` (+0x18 rate, +0x20 `1e9 / rate`), the step of the time component, then the physics (`sub_59C5F40`) |
| time component | | `ADDR_GAME_LOOP_CONTEXT` `0x28`, `ADDR_GAME_LOOP_TIME_INDEX` `0xca45c68` | `0x54d1f6..0x54d220`: `rcx = [rdi+28h]`, `edx = dword_CE45C68`, `r8 = byte [rcx+rdx+140h] ? rcx+rdx : 0`, `rcx = [r8+60h]`: the plugin calls only when the byte is set and `[+0x60]` is readable |

Console test 2026-10-23 (`41db7ce`, removed since): calling the setter with 60 works (`30 -> 60 (now 60)`), the game puts
30 back on its own at each state change, and the flip rate stays at 30-32 a second while the game runs at **half speed**:
it takes one simulation step a frame, of 1/60 s at 60. So the frames are not paced by the simulation rate; with immediate
flips the rate moves (30.0-32.0), so no fixed cap either. Deduced: the CPU frame takes ~31-33 ms on the PS4 (Jaguar);
dynamic resolution and flip mode cannot move it. `fps60_sim` was removed; the setter site and the game-loop addresses are back
for slow motion (`skater_api.md`, 2026-12-13).

## Engine perf overlay probe (`perf_overlay`, off)

PerfOverlaySettings: TypeInfo `0xcd707d0` (`rs_PerfOverlaySettings_type`, `ADDR_PERF_OVERLAY_SETTINGS_TYPE` `0xc9707d0`),
TypeInfoData `0xc73d1c0` (size `0x118`, 84 fields, records `0xc0c1a80`), static init `sub_7BC0E30` (class name `0x7bc6173`).
The PerfOverlay component (`sub_7B32C00`, built by `sub_7900420`) allocates its settings (vtable `0xc0c1a58`, `[+8]` =
the TypeInfo) and registers them as `"PerfOverlay"`. Fields written 1: DrawFps (17, record `0xc0c1c18`, hash
`0x2000_5b850475`, offset `0x104`), DrawSim (18, `0xc0c1c30`, `0xf8`), DrawGpu (19, `0xc0c1c48`, `0xfe`), all bool.
Console test 2026-10-23: the lookup finds the instance (`DrawFps 0 -> 1` logged) and nothing is drawn: retail does
not draw the perf overlay. Probe removed (sites, type, key).

## Open points

- Whether this platform takes the dynamic resolution path at all (the flag at `+0x57` above): to see on console (sharper
  or softer image under load, no log of the regulator yet).

- Not tested on console. Whether the GPU holds 60 (skate. was shipped capped at 30 on PS4) is unknown: frames that miss a vblank wait for the next.
- The simulation: SimulationTimeSettings ForceSimRate / MaxSimFps (`skater_api.md`) are shown in the SKATER page. If the PS4 data sets
  the simulation rate to 30, the game logic stays at 30 steps a second whatever the flip rate. Not changed here.
- The code bytes are written from the game thread while the render thread may run; set_vsync only runs when the display is (re)configured.
