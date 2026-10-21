# Physics tuning asset and the per-skater block (1.29) — confidence `probable`, not ported

ReSkate: `Extension/Skater/physics_tuning*.cpp`, `Build/20260929/physics_tuning.h` (PC: asset global RVA `0x7785dc0`, `refresh_block` `0x4750f30`).
IDA `eboot_129.i64`, 2026-10-21. Module offset = IDA - `0x400000`.

| item | IDA | module offset | proof |
|---|---|---|---|
| `refresh_block(block)` | `0x86d3240` (2955 bytes) | `0x82d3240` | stores `[rdi+0x7d0..0x7dc]` first like the PC function; then copies ~60 asset fields `[r14+0x3770..0x4560]` into `[rdi+...]`, curves through `sub_77C9B40` |
| asset global `engine tuning` | `qword_CDF3198` | `0xc9f3198` | `r14 = qword_CDF3198` is the asset the function reads (PC asset size `0x4580`: the largest offset read is `0x4560`) |
| first 16 bytes of `refresh_block` | | | `55 48 89 e5 41 56 53 c5 fa 10 05 61 4e 72 04 48` (RIP-relative at byte 8: not hookable by the SDK detour; it is only called) |

The block is `core+0x418` (`0xc98` bytes), `core` = the skater component's physics core (the one No Bail and noclip find, `skater_noclip.md`).
Writing asset floats then calling `refresh_block(core+0x418)` applies a change to the live skater.

## Why it is not ported yet
ReSkate names every field from the game's EBX data (`Jump.MaxHeight`, ...). The plugin has no EBX reader, so sliders on raw
offsets would be meaningless. Options: (a) port a short list of fields whose names are known from the PC trainer and check each
offset against the PC `physics_tuning.h` groups (Footplant `0x20`, Trucks `0x2a0`, Jump `0x2e10`, Mode `0x435c`, Deck `0x43d8`, Wheels `0x452c`);
(b) read the field names from the in-memory TypeInfo (hash to name). Not started.
