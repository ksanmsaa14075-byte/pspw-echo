# No Bail: physics state selector (1.29)

Confidence: **`probable`** (IDA `eboot_129.i64`, 2026-10-21, never run on the console).
ReSkate: `Extension/Skater/no_bail.cpp` `choose_state`, `Build/20260929/no_bail.h` `choose_physics_state_contract` (PC RVA `0x4745a70`).

| site | offset (IDA - 0x400000) | first 16 bytes |
|---|---|---|
| `choose_physics_state` (IDA `0x86d40a0`, 6782 bytes) | `0x82d40a0` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` |

## Proof
- `uint32(selector, current)` returning state codes 100..702; its returns include 300 (WipeoutGround) and 504 (Offboard), as the PC selector.
- Same shape as PC: `state ± 100` ladder, tests `ctx & 0x8000` (bail request, `context+13c4` bit 15) before `return 300`.
- Single caller `0x8630440` (IDA, 369 bytes): the remap 300 -> 504 of the PC caller.
- Prologue (20 bytes, no RIP use): `push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0xc8`. The function may read xmm0/xmm1 (decompiler shows two float inputs): the hook forwards both.

## Plugin
`src/features/skater/no_bail.c`: forwards, and returns `current` instead of 300 while `no_bail=1`. Hook key `no_bail_hooks`, toggle `no_bail` (SKATER page).
Differences from ReSkate (on purpose, first step): every selector is filtered (no local-skater check); the cause collector
(`reset_bail_causes`), the animation request (`context+13d4` bit 27) and the impact calls are not touched, so the bail animation may still play.
To check on console: the skater stays on the board/feet at a wipeout, no crash, no stuck state.
