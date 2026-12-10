# HUD corner hidden for plugins, plugins' score line (1.29) — confidence `à vérifier`

`src/features/skater/hud_corner.{h,c}`, `src/features/plugins/api_hud.cpp` (`reskate.hud.corner`, `reskate.hud.score_line`).
ReSkate: `Extension/UI/hud_corner.cpp`, `hud_stack.cpp`, `score_line.h`; `Build/20260929/hud_corner.h`;
`Extension/Plugins/plugin_api_world.cpp` (bindings), `plugin_game_runtime.cpp` (`hud_corner`, `score_line_refusal`).
IDA `eboot_129.i64`, 2026-12-10. Module offset = IDA − `0x400000`.

## No new address

Everything goes through functions already in `addr.h`:

| use | entry | fiche |
|---|---|---|
| record, value, field handle | `model_record`, `model_value`, `model_field` | `ui_hub_tiles.md` (`validé console`) |
| model create, publish | `ADDR_CHALLENGE_SITES[0]` `model_create`, `[1]` `model_publish_value` | `progression_challenge_catalog_natives.md` |
| registry | `ADDR_UI_MANAGER` + `ADDR_UI_MODEL`, roots `+0x98/+0xa0`, types `+0x600/+0x608` | `ui_hub_tiles.md` |
| game writes of the score HUD | site `model_write` `0x17f4930` (hook `trick_feed_hooks`) | `skater_score_hud.md` |
| asset name | `asset + 0x18` (PC `reference_lists::asset_name`) | `ui_hub_tiles.md` (backdrop probe) |

Checked again in IDA for the score hold: `rs_model_publish_value` (`0x1bd42a0`) takes the lock at `a1 + 3872` (`0xf20`)
and calls `rs_model_write(a1, a2, a3, a4, 0)` (`0x1bf4930`) with the same data pointer `a4`. Our own publish therefore
reaches the hook with our pointer (`&k_switches[i].down`), which is how the hook tells it from the game's writes (PC
`hud_corner.cpp` does the same).

## UI data (checked at run time, never patched)

PC `Build/20260929/hud_corner.h`; hashes are Frostbite UI schema/field hashes, the same on both platforms if the
schemas did not change between PC 0.32.2 and PS4 1.29. Each lookup fails soft (log `hud corner: <why>`, corner left).

- `HudViewModel` `0xe4c44873`, field `DpadScoringStack` `0xeae7b84f`.
- `StackViewModel`: `Items` `0x61742cb4` (= `hub.c` `MENU_ITEMS`), `DefaultTransitionStyle` `0x54c9abee` (16 bytes).
- `StackItemViewModel` `0xbd3e10f0`, 1424 bytes (= `hub.c` `MENU_STACK_STRIDE`): `Key` `0x1e95752c`, `Priority`
  `0x644a8875`, `TransitionStyle` `0xd78d240b`, `Content` `0x716496c8` → `Blueprint` `0x8d1441c7`.
- The d-pad's item: `Content.Blueprint` asset named `UI/Features/HUD/Dpad/Widgets/HUDDpad_Widget`.
- `ScoringHUDViewModel` `0x9b74fc7c`: `HudWidgetActive` `0x3aa2f739` (1 byte, held 0), `ScoringWidgetExtraInfoStyle`
  `0x0426783f` (4 bytes, held 2 = None), `SequenceState` `0x7f3e74e7` (4 bytes, held 0).

## Behaviour and differences with ReSkate

- D-pad: an empty item of ours, key `"RSHC"` `0x52534843`, priority 2, appended to the d-pad's stack (the d-pad hides
  when it is not alone, PC measure: priority 4 does not count). ReSkate takes the item out to give the d-pad back;
  OrbiSkate has no model destroy, and taking an item out moves the later rows (the engine's copy may free a moved row's
  arrays). So the item stays and its priority goes to 4. To verify on console: the d-pad comes back at priority 4.
- One item model per HUD registry, never destroyed (leak of one model per level load while a plugin hides the corner).
- Score HUD: as PC, three fields published down and the game's later writes swapped in the `model_write` hook, the
  game's value kept and published back on release. Without the hook only the d-pad hides.
- Score line: not put into skate.'s score HUD (PC `score_line_hud.cpp` pushes a `ScoringHUD_Widget` item, which needs its
  blueprint type address, not found on 1.29). OrbiSkate's overlay draws it in its top-left pills (rows `TRICKS` and
  `SCORE`, `LINE` when closed); `timer` is validated but not drawn. Refusals ported: multiplayer session, menu open,
  corner hidden, score HUD not loaded, skate.'s own line (ActionActive, Multiplier > 0 or LineScore > 0, then 500 ms).
  Not ported (no reader on PS4): throwdown/match, challenge/activity, replay editor.

## Console test

Sample plugin `notes/plugin_samples/hud_demo/`. Expected log lines on a failure: `OrbiSkate: [+N ms] hud corner: <why>`.
To verify: the d-pad hides and comes back; the score HUD stays down during a line while hidden and comes back after;
`Multiplier` reads 0 at rest on PS4 (else the score line is always refused with "skate.'s own line is showing").
