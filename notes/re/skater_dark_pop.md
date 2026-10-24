# Dark Pop: 601 route through the physics state selector (1.29)

Confidence: **`probable`** (IDA `eboot_129.i64`, 2026-10-24, never run on the console).
ReSkate: `Extension/Skater/no_bail.cpp` "Dark Pop" (`dark_pop_before` / `dark_pop_after`), UI
`Extension/UI/Overlay/skate_menu_skater.cpp` `dark_pop_controls`. Uses the existing `choose_physics_state` hook
(`notes/re/skater_no_bail.md`), no new hook or patch.

| site | offset (IDA - 0x400000) | first 16 bytes | use |
|---|---|---|---|
| `rs_choose_physics_state` (IDA `0x86d40a0`) | `0x82d40a0` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` | hooked by no_bail.c (bytes checked there) |
| `rs_board_respawn_upright` (IDA `0x86378d0`) | `0x82378d0` | `55 48 89 e5 41 57 41 56 41 54 53 48 83 ec 60 4c` | proof only, never called or hooked |

## PS4 1.29 is post-0.32.0
The selector has the 0.32.0 bit layout (the "X" signal gone): its 201 case starts with
`(~qword[ctx+0x13ba] & 1<<63 | ~byte[ctx+0x13c2] & 4) == 0 -> 601`, its 601 case is
`qword[ctx+0x13b2] & 0x8000 -> 300; qword[ctx+0x13c2] & 2 -> stay; (via LABEL_116) qword[ctx+0x13b2] & 1<<27 -> 201; else 200`,
exactly the PC chooser ReSkate describes. So the pre-0.32.0 dark pop is gone on PS4 too and the port applies.
Difference: in the PS4 200 case the 601 test comes after the 300/500/501/504/203/600 tests (PC: first). The early dismount
(200 -> 504 on an armed dark flight) is therefore sent to 601 after the call, as ReSkate does.

## Context packed words (shift -0x12 from PC)
The selector loads `qword[ctx+0x13b2]`, `qword[ctx+0x13ba]`, `qword[ctx+0x13c2]`, `dword[ctx+0x13ca]`, `word[ctx+0x13ce]`
(IDA `0x86d40a0`, decompile lines "v24/v21/v156"). Matched with PC +0x13c4/+0x13cc/+0x13d4:
- `0x13b2` bit 15 -> 300 (PC +0x13c4 bit 15, impact bail); producer `or byte [ctx+0x13b3], 0x80` in IDA `0x86a7f80` (collision).
- `0x13b2` bit 14: `or byte [ctx+0x13b3], 0x40` in IDA `0x86581d0` = `skater_motion` (PC: the mover raises +0x13c4 bit 14).
- `0x13b2` bit 27 -> 201 (PC +0x13c4 bit 27, jump fired).
- `0x13ba` bit 63 + `0x13c2` bit 2 -> 601 (PC +0x13d0 bit 31 + +0x13d4 bit 2, the route bits).
- `0x13c2` bit 1 -> stay in 601 (PC +0x13d4 bit 1); `0x13c2` bit 8 -> 504 (PC +0x13d4 0x100, dismount).
Derived by the same shift, **not seen in a PS4 consumer** (cleared only, in 601 and the guard): PC +0x13c8 0x2c000
(`0x13b2` bits 46/47/49), PC +0x13cc 0x400 (`0x13ba` bit 10), PC +0x13d4 bit 27 bail animation (`0x13c2` bit 27).
The words are not 4-aligned on PS4: the plugin sets/clears single bits with byte-wide atomics.

## Selector and board
- Selector ctor (IDA `0x8628554..0x8628582`, in `0x8626890`): a 0x50-byte object gets `{core+0x3b8, core+0x3c0}` at +0 and
  `{core+0x430, core+0x438}` at +0x10, stored at `core+0x440` (`48 89 83 40 04 00 00`). Caller IDA `0x8630440` passes
  `[core+0x440]`. So selector+8 = physics context (PC: same), selector+0x10 = board wrapper (core+0x430).
- `rs_board_respawn_upright` (IDA `0x86378d0`): `rbx=[core+0x430]; r14=[rbx+0x10]; rax=[r14+0x20]`, loads the 4x4 at
  `rax+0x9a0`, `vucomiss 0, [row1.y]` (`rax+0x9b4`) -> if below 0, rotates the board and raises row3.y (position): it puts an
  upside-down board back upright. So the board's up axis height part is `float [[[wrapper+0x10]+0x20]+0x9b4]`.
  With PC's body layout (stride 0x130, up axis y at +0x34) this is body 8's up axis (0x8*0x130+0x34 = 0x9b4); the game
  also caches `wrapper+0x18 = parts+0x990`. PC ReSkate reads body 0; PS4 reads the body the game itself tests.

## Plugin
`src/features/skater/dark_pop.c`, called from `no_bail.c` around the selector (`rs_dark_pop_before` / `rs_dark_pop_after`).
Switch `dark_pop` (off by default; off = nothing read or written). Needs `no_bail_hooks` (on by default) and the pad hook
(`overlay_probe`, `overlay_pad_raw`).
- Arm: in 200..299, D-pad Left/Down/Right (`ORBIS_PAD_BUTTON_*`) with board up < -0.3; disarm above +0.3 or off the air.
  One press per pop (D-pad must be let go after a routed landing).
- Landing tick (current 201, still dark): raise the two route bits before the selector, put them back after.
- 601: before each call clear the bail bits and the stay bit (ReSkate `route_stay` 0); 300/504 become the current state.
- Pop: 12 guarded ticks (bail bits cleared, 300/504 refused), ReSkate `route_guard_default`.
Not ported (ReSkate later layers): unpatch + hold (board-placement hook), keep speed, launch strength, hold flight,
re-aim, feet-only hold, board freeze, hide the D-pad from the game, probe CSVs, pending-cause reset (`core+0x428`).

## Boosts
Not ported here: ReSkate's boosts write every physics body's velocity (+0x70, flags +0x60 | 8) from its physics-update
hook, which on PS4 belongs to noclip.c (being rewritten). The BOOSTS card still calls `rs_skater_boost` (noclip.c).

## To check on console
Log lines `dark_pop:` (armed / routed to 601 / pop / let go). With `dark_pop` on: a dark catch + D-pad + dark landing
should log `routed to 601` then `pop ... 601 -> 200` and throw the skater up. Watch for a stuck 601 (`let go after 180
ticks`), a bail right after the pop, or D-pad Right opening the Quick Drop radial in the air.
