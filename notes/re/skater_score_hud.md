# Score HUD and trick feed (1.29) — confidence `probable`

`src/features/skater/score_hud.{h,c}`, SANDBOX page (MAP & HUD) cards SCORE HUD and TRICK FEED.
ReSkate: `Extension/Skater/score_hud.cpp`, `trick_feed.cpp`, `skater_events.cpp`; `Build/20260929/hud_corner.h`, `ui_model.h`.
IDA `eboot_129.i64`, 2026-10-23. Module offset = IDA − `0x400000`.

## New address

| item | IDA | `addr.h` | first 32 bytes |
|---|---|---|---|
| `rs_model_write` (`sub_1BF4930`, 1382 bytes) | `0x1bf4930` | site `model_write` `0x17f4930` | `554889e54157415641554154534883ec684989d7488b15e510650a4489458c45` |

Proof: PC `ui_model::model_write` (`0x19248b0`, `(manager, handle, type, value, flag)`) is the callee of the publish the
native menu uses (`0x1924850`), which takes the model lock at `manager + 0xf20`. PS4 `rs_model_publish_value` (`0x1bd42a0`,
already PC `0x1924850`, `progression_challenge_catalog_natives.md`) takes the lock at `a1 + 3872` (= `0xf20`) and calls
`sub_1BF4930(a1, a2, a3, a4, 0)`: same callee, same 5 arguments (the 5th is the flag, `[rbp-0x74] = r8d`). 20 callers
(the publish, array/path/data setters `sub_1BD27F0`, `sub_1BD31A0`, `sub_1BF98E0`...), as PC's three other writers.
Prologue 17 bytes `push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x68`, no RIP use (the first is at +0x14).
Renamed `rs_model_write` in IDA with the `addr::` comment.

## Reused (no new address)
- Score HUD: the model registry walk of `hub.c` (`ui_hub_tiles.md`, `validé console`): `model_record`, `model_value`,
  `ADDR_UI_MANAGER`/`ADDR_UI_MODEL`, roots at manager `+0x98/+0xa0`, type table `+0x600`.
  Schema `ScoringHUDViewModel` `0x9b74fc7c` and the field hashes (LineScore `1086322279`, IsSlam `2943226809`, Multiplier
  `1782700230`, ActionActive `2058053468`, SequenceHeader `3018447676`, SequenceDescriptor `3894822438`, SequenceState
  `2134799591`) are UI data, not eboot: checked at run time only (the log prints `score hud: ScoringHUDViewModel ...` with
  each field's offset and size, or `missing`).
- Wipeout: the No Bail hook (`skater_no_bail.md`) reports the state it chose on each decision; 300 (WipeoutGround)
  breaks the trick watch.
- Trick feed: SmokeyDawg58's member ids (PC `trick_feed.cpp`: name `0x2`, side `0x9c`, landing `0x34`, body spin `0xbc`,
  board spin `0xac`, stance `0x4e`, late `0x7c`, darkflip `0x10d`, dark catch `0xfd`, low 16 bits of the handle) and
  `ADDR_STRING_TYPE`. **Not checked on PS4**: the ids are UI data indices; if 1.29's data differs nothing matches and the feed stays empty
  (every note also has to pass ReSkate's text checks: `ID_TRICK_`, `ID_STANCE_`...).

## Config
`score_hud=1` (game thread, read-only), `trick_feed_hooks=1` (hook installed at load, forwards unchanged), `trick_feed=0`
(SKATER > TRICK FEED checkbox: the hook reads only while it is on).

## Hall of Meat
Removed from the plugin (1.29, 2026-10-25): it is a ReSkate mod now (`contrib/plugins/hall-of-meat`), shipped like any
other mod, so the bail counters, the bail durations and the slam line score are no longer read. Its score comes from the
ragdoll's contacts per bone (`skater_physics::read_step`, `skater_body.h`), not mapped on PS4. Only the wipeout state
stays, as the trick watch's input. The overlay only draws while the menu is open, so there is no HUD on screen during
play.
