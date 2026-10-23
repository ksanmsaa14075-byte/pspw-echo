# Overlay GPU path (`gpu_overlay`, default on) — confidence `à vérifier`, nothing tested on console

Why: the CPU path (`overlay_00_plan.md`) writes into a display buffer the display is already scanning (race: flicker). Here the GPU
copies the panel before the flip.

## Design (no official SDK: OpenOrbis, GoldHEN SDK `Detour`, opengnm PM4 definitions)
- Hook `sceGnmSubmitAndFlipCommandBuffersForWorkload` in libSceGnmDriver (`sceKernelDlsym` on the module whose name contains
  `GnmDriver`, inline `Detour`). The game calls it from `Engine.Render.Core2.PlatformPs4.prx` (Ex's runs, `overlay_00_plan.md`).
  Signature = opengnm `gnmdriver.h` (workload, count, dcb[], dcb sizes, ccb[], ccb sizes, video out handle, buffer index, flip mode, flip arg).
- When the menu is open (and the game is in a level), the hook appends one command buffer to the arrays (count + 1, a NULL/0 constant
  command buffer entry for it if the game passes ccb arrays). The flip is appended by the driver after the last one.
- Our command buffer: `ACQUIRE_MEM` (wait for CB/DB writes, same encoding as opengnm `sceGnmDrawCmdWaitGraphicsWrite`), then one
  `DMA_DATA` per run (encoding of opengnm `sceGnmDrawCmdCopyMemory`, `CP_SYNC`), from the staging set to `g_buffers[buf_idx]`.
- The panel is converted once into the display format **in tile order** (`g_order`/`g_runs`, `RS_UI_X/Y` multiples of 32 → 265 runs),
  so a run is a plain copy. Two staging sets in direct memory (`sceKernelAllocateDirectMemory` type 3 WB_ONION, map prot 0x33), swapped
  at least 4 flips apart (the GPU may still read the previous one). 4 rotating command buffers of 16 KB.
- Overlay thread: only keeps the staging set up to date (`gpu_update`). The hook builds the command buffer on the game's render thread.

## Unknowns (what the first run must tell)
- `overlay gpu: direct memory allocation … failed`: the game may hold all of the direct memory budget.
- `module '…' sceGnm… -> 0x…`: symbol found? `Detour_DetourFunction failed` or a wrong displaced size: the prologue is not hookable.
- `gpu submits N injected M` in the 600-flip log line: N = 0 means the game does not go through this export.
- Ex's earlier attempt (an extra DCB spliced into ForWorkload) crashed: if this one does too, the likely suspects are the packet
  encodings, the command buffer address range (must be GPU-visible), or the ccb array handling.

## Run of 2026-10-23 (build acca3a8): GPU hang — `gpu_overlay` off by default

Menu opened and closed once without trouble; opened again, the left stick moved down in the menu: the game froze and
crashed. Klog after the crash: `Hp3d time out 0x8002003c`, GPU units busy (DB, CB, SPI, SC, PS on SE1), then
`GnmCompositor Reset Sequence Start` and the system UI killed and restarted in a loop ("Killing Shell UI since HP3D has
timed out"); the screen showed a purple, then blue checkerboard (user photos). No `crash:` line in our log: a GPU hang,
not a CPU fault. Deduced: our injected command buffer (ACQUIRE_MEM + DMA_DATA into the display buffer) left the GPU in a
bad state; which packet is not known. `gpu_overlay=0` by default (CPU path) until the command buffer is checked.

## Crash 5 s into San Van with gpu_overlay=0 (runs of 2026-10-23, 4 in a row, reboot did not help)

Crash line: rip `e+0x4ce25d1` = IDA `0x50e25d1`, `mov dword ptr ds:0, 0` right after the game's fatal-error print
"scePthreadMutexInit returned %d; out of OS resources?" (`sub_50E2510`), error `0x8002000c` (ENOMEM); callers: audio
bank load (`sub_1508670` → `sub_1369630` "bank load request" → `sub_13643B0`). The only difference with the runs that
loaded (gpu_overlay=1): the CPU path malloc'd the 3.1 MB panel image, on top of the 6.2 MB blit table malloc'd in both
modes, all from the game's own malloc heap. Deduced: the game's heap ran out. Both tables are now static in the plugin.
