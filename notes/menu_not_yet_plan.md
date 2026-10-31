# Menu rows still "NOT YET": plan (1.29)

Study of 2026-10-31. Scope: the `not_yet(` rows of `src/features/debug_ui/menu.cpp` except Missions, Park editor / Park mods,
Music, Mods and Performance HUD. Classes: **(a)** doable with what `addr.h` already holds, **(b)** needs new functions
(located here or still to locate), **(c)** blocked. Ordered from cheapest to most expensive. Nothing here is tested on the
console; every "test" line is what the user has to check.

| # | row | page | class | new address |
|---|---|---|---|---|
| 1 | Hide game UI | SETTINGS > ON SCREEN | a (already built) | none |
| 2 | Teleport | SANDBOX > PRACTICE | a (already built, row stale) | none |
| 3 | Return after a bail | SANDBOX > PRACTICE | a | none |
| 4 | First person in the camera cycle | SKATER > FIRST PERSON | a | none |
| 5 | Post processing | MAP > TIME AND WEATHER | b, located | `world_post_processing.md` |
| 6 | Crowds | MAP > LAYERS AND CROWDS | c for "on", a for "off" | none |
| 7 | Speed and air HUD | SANDBOX > MAP & HUD | a | none |
| 8 | Revert Boost | SKATER > CHEATS | a | none |
| 9 | Spring (camera arm) | SKATER > FIRST PERSON | a | none |
| 10 | World layers | MAP > LAYERS AND CROWDS | a (+ data port) | none |
| 11 | Keyframe smoothing | SKATER > FREECAM | b, located | `replay_keyframes.md` |
| 12 | Presets and dials | SANDBOX > TUNE | b, partly located | `skater_physics_tuning.md` |
| 13 | Randomize on launch | MAP > PARKS | b, not located | none yet |

---

## 1. Hide game UI — (a), already built — **done, works on console (2026-10-31, 27ab4c0)**

- Addresses: `ADDR_RIME_SETTINGS_TYPE`, site `setting_ui_draw` (`notes/re/skater_hide_hud.md`, `probable`).
- Already implemented: `rs_skater_set_hud_hidden` / `rs_skater_hud_hidden` (`skater_api.c` `hud_tick`), already on the HOME tile
  `HIDE HUD`. Only the SETTINGS row still says NOT YET.
- Step: replace `not_yet("Hide game UI", …)` with a `toggle_row` on `rs_skater_hud_hidden()` / `rs_skater_set_hud_hidden()`,
  disabled while `!rs_skater_hud_ready()`.
- Test: toggle on in a level → HUD (d-pad corner, score HUD) gone, OrbiSkate menu still drawn; toggle off → HUD back. Log
  `hide hud: RimeSettings … DrawEnable was 1, now 0` then `back to 1`. Also check that the pause menu still draws (known risk).

## 2. Teleport — (a), already built; the row text is stale — **done, works on console (2026-10-31, 7a96e5f): one saved spot**

- Addresses: site `teleport_request`, `local_skater_transform`, `ADDR_TELEPORT_MANAGER` (`notes/re/skater_teleport.md`, `probable`).
  The menu says "No teleport native found on PS4 yet": wrong since `3fa55e9`; `rs_skater_teleport*` exist and TELEPORT TO FREECAM uses them.
- Step: ReSkate's TELEPORT card (`Extension/Trainer/trainer_page.cpp` ~1495): a saved spot (3 floats), SET IT TO HERE / GO THERE,
  plus X/Y/Z sliders. Needs one getter `rs_skater_position(float out[3])` reading `local_skater_transform` (translation row)
  on the game thread and caching it for the menu. GO THERE = `rs_skater_teleport(x, y, z)`.
  Not ported: ReSkate's `waypoint` (pause-map marker) and `ground` (topmost surface): need the map waypoint and a ray query, not located.
- Test: SET IT TO HERE, skate away 50 m and 300 m, GO THERE: skater back at the spot, same heading; log `teleport … mode 0` (near)
  then `mode 1` (far) with the state changes.

## 3. Return after a bail — (a), after row 2 — **done, works on console for a ground wipeout (300) (2026-10-31): back to the TELEPORT spot, no markers per map**

- Addresses: those of row 2 + the No Bail selector hook (`choose_physics_state`, `notes/re/skater_no_bail.md`), which already fans
  the chosen state out to `rs_score_hud_note_state` / `rs_first_person_note_state`.
- Step: ReSkate trainer MARKERS card (`trainer_page.cpp` ~1480: markers per map, "Return after a bail", "Return delay"). Add
  `rs_markers_note_state(state)` beside the other two: on a 300 (WipeoutGround) or 504 chosen, arm a timer; the client tick
  teleports to the selected marker after the delay (default 1.5 s) once the manager is idle. Markers saved per map in `menu.ini`
  (key = level name already known to travel). Needs `no_bail_hooks=1` (hook installed without No Bail itself filtering).
- Test: place a marker, turn the option on with No Bail off, bail: skater put back at the marker after the delay; with No
  Bail on, nothing happens (no wipeout). Log one `markers: return after bail` line per bail.

## 4. First person in the camera cycle — (a) — **done, works on console (2026-10-31)**

- Addresses: none new. UseHighCam writes go through `native_set_hook` (`src/features/profile/native_settings.c`,
  `notes/re/profile_native_settings.md`, `skater_low_camera.md`); first person exists (`first_person.c`).
- Step: port `Engine/Game/Skater/first_person_cycle.h` `cycle_height_write` (pure logic) into `native_set_hook`: when the key is
  `UseHighCam` and the option is on, replace the written bool with `write.high` and leave the step (enter / leave) for the
  client tick, which calls `rs_first_person_set`. Flags published each tick (enabled, first person on, can enter = on board, no
  Freecam), ignored if older than 250 ms, as ReSkate. Setting `camera_cycle` in `RsFirstPersonSettings` + menu.ini.
- Known trap (`skater_low_camera.md`): the press that opens the overlay menu also writes UseHighCam. The cycle must ignore the
  write that comes with the menu combo (overlay open in the same 100 ms), or opening the menu enters first person.
- Test: on the board, R3 three times: high → low → first person → high. On foot: R3 only switches heights. Opening the menu
  does not change the camera.

## 5. Post processing — (b), addresses located (`notes/re/world_post_processing.md`, `probable`) — **done, works on console (2026-10-31)**

- New: `GlobalPostProcessSettings` TypeInfo pointer IDA `qword_CD6B0E0` (module `0xc96b0e0`); records FilmGrainEnable
  (module `0xbcbdc78`, `+0x31e`), VignetteEnable (`0xbcbdb40`, `+0x352`), DdcDirtyVersion (`0xbcbe6e0`, `+0x1a8`), all = PC offsets.
- Step: add the type and three record sites to `addr.h` (checked like `setting_ui_draw`); a `post_process.c` on the client tick:
  `settings_object(type)`, write the two bools for the player's choice (Level's own / Off / On), then bump `DdcDirtyVersion`;
  give the game's values back on Level's own. Two toggles + RESTORE DEFAULTS, saved in menu.ini like fog.
  Chromatic aberration: not located (ReSkate filters a render pass mask), leave out.
- Test: in San Van, Vignette off → the dark edges go; Film grain off → no grain (most visible at night). If nothing changes,
  the renderer does not re-read on the version bump: log the object address and the version before/after.

## 6. Crowds — (c) for turning them on; (a) for turning them off — **closed 2026-10-31: blocked; the off part is already automatic on Slim/Fat (d789ea4), the row says why**

- `notes/re/world_population.md`: EA disabled moving vehicles and pedestrians on PS4/Xbox One (patch notes). The server realm
  spawns 75 cars / 300 pedestrians, nothing reaches the client; ghost relevance patches did not help. **Showing crowds is blocked.**
- What can be offered: the switch that turns the invisible server population off (`population_off_base`: NOPs on the 6-byte
  stores of `population_enable_traffic` / `_pedestrians`, already in addr.h). It is a load-time patch, so the row would be a
  config toggle ("Population off, applies after a restart") rather than a live switch.
- Step: `cfg_toggle("Invisible population off", …, "population_off_base")` with the restart note; or drop the row.
- Test: with it on, the log line `population: … off` and no whistles / skateboard sounds at San Van (user report of 2026-10-29).

## 7. Speed and air HUD — (a)

- Data, all in addr.h: speed = board root body velocity (`[[core+0x430]+0x10]+0x20` bodies, body 0 `+0x70`; used by boosts /
  dark pop), position/height = `local_skater_transform` translation; air = No Bail selector states (in air: 200/201 and the
  air states the selector reports; landing 100). Air time = time between leaving and re-entering a riding state; height = max y − takeoff y.
- Drawing: the overlay only draws ImGui with the menu open; nametags and chat already draw with the menu closed through their
  own sheets (`overlay.c` ~536 / ~664). The HUD needs a third small sheet the same way (text rendered by the ui thread, written by
  the flip thread). This is the costly part.
- Step: `speed_hud.c` (data on the selector hook + client tick), sheet in `overlay.c`, toggle in SANDBOX > MAP & HUD.
  ReSkate's "jump read-out" (takeoff speed, distance…) can follow later.
- Test: HUD in the corner with the menu closed; speed ~0 standing, rises when pushing; air time ~0.6 s on a flat ollie; the
  numbers freeze at the landing.

## 8. Revert Boost — (a)

- ReSkate: `Extension/Skater/client_noclip.cpp` `trainer_revert_boost` (+ `revert_boost_amount`, `RevertTuning` thresholds),
  `no_bail.h` `watch_revert_spin` (turn over the flight measured every physics step).
- Addresses, all in addr.h: the selector hook (physics thread, every step), the skater core / selector (`ADDR_SELECTOR_*`), the board
  holder and its 9 bodies (`ADDR_HOLDER_BOARD_PHYSICS`, `ADDR_PHYSICS_BODIES`, `ADDR_BODY_SIZE`, `ADDR_BODY_VELOCITY`,
  `ADDR_BODY_FLAGS` bit 8), the rig bodies (`ADDR_RIG_*`), the skater root (`ADDR_CTX_ROOT_*`). Body rotation rows at body `+0x20`.
- Step: in the selector hook, track yaw of the root and of the board body 0 from takeoff (air state) to landing; on landing
  into a riding state (100..199) with board-vs-body offset ≥ min_twist and spin ≥ min_spin, scale XZ of every body's velocity
  by `(speed + added) / speed`, set flag bit 8, cooldown. Keep ReSkate's numbers (bend +2..+2.6 m/s, auto revert +1.5).
  Needs `no_bail_hooks=1`.
- Test: a 180 landing that auto reverts → visibly faster after; a clean 180 → no boost. Log one line per landing with the
  outcome text ReSkate uses ("boost", "no boost: clean landing", …).

## 9. Spring (camera arm) — (a) — **done, works on console (2026-10-31)**

- ReSkate: `Engine/Game/Skater/first_person_spring.h` (pure math: `Spring`, `FrameSpring::sample`, `Settings` up/down/left/right
  strengths), used in `client_first_person.cpp` (`arm.spring.sample(matrix, settings, origin)`). No address.
- Step: port the header to C (`first_person_spring.c`), add `spring`, `up/down/left/right` to `RsFirstPersonSettings` and
  menu.ini, call it on the head matrix in `first_person.c` before `free_camera_set_transform`.
- Done: `spring()` in `first_person.c` after `target()`, in the shared `publish` (render pose path, tick as fallback). Elapsed
  time from `sceKernelGetProcessTime`, so two samples in one frame (render + tick, or render twice) each integrate only their
  share: one state, no FrameSpring replay. Reset on > 0.25 s, > 5 m, Spring off, or a new camera. menu.ini `fp_spring*`.
- Test: Spring on, skate and stop: the view lags then settles, no jitter at constant speed; off = today's behaviour.

## 10. World layers — (a), plus porting a data catalog

- Addresses: the time-of-day hooks already cover it (`notes/re/world_time_of_day.md`: SubWorldReference ctor/dtor/event, event
  clone, `+0x80` handle, `+0x148` loaded, data `+0xd8` bundle). ReSkate's world layers are the same mechanism on more bundles.
- Step: keep every SubWorldReference entity in the ctor hook (today only `tod_<n>_`), port `Engine/Game/World/world_layer_catalog.h`
  (bundles, parents, autoload: data, no addresses) and the load/unload rule of `local_world_layers.cpp` (`ensure_seasonal_state`),
  shared with time of day. Menu: one row per catalog layer of the current map, Level's own / Off / On.
- Depends on time of day working on the console (bundle offset `+0xd8` is its least certain item): validate that first.
- Test: on San Van, turn a seasonal layer (e.g. Halloween props) on and off: props appear / disappear within seconds; log
  `world layers: load/unload <bundle>`.

## 11. Keyframe smoothing — (b), located (`notes/re/replay_keyframes.md`)

- New (IDA): manager `qword_CA29C48` (`probable`), `rs_replay_keyframes_session_rebuild` `0x20f53b0` (`à vérifier`),
  `rs_replay_keyframes_slot_build` `0x20ffca0`, `rs_replay_keyframes_slot_unwrap` `0x20ffb00` (`probable`), component
  `qword_CA29C40` whose vtable `+0x20` receives the built segment array.
- Blocker for a 1:1 port: PC hooks `segment_build`, which Clang inlined into the rebuild. Plan: swap the component's vtable slot
  `+0x20` and rewrite the segments (PS4 stride 0x1f0, PC layout inside) with ReSkate's `replay_curve` σ tangents before
  forwarding; a setting change calls the rebuild on the game thread. Read the `+0x20` callee's arguments first.
- Test: replay editor, free camera with 4+ keys of uneven spacing: with smoothing on, no speed change at each key; every key
  still met. Off = game's playback.

## 12. Presets and dials (physics tuning) — (b), the hard part is the names

- Located (`skater_physics_tuning.md`, `probable`): `refresh_block` IDA `0x86d3240`, asset global `qword_CDF3198`, block `core+0x418`.
- Missing: field names. The PS4 eboot holds no `SkatePhysicsTuning` string; ReSkate names fields from EBX. Options:
  (1) a short list of dials whose PC offsets (group bases Footplant `0x20`, Trucks `0x2a0`, Jump `0x2e10`, Mode `0x435c`, Deck
  `0x43d8`, Wheels `0x452c`) are checked against what `refresh_block` copies on PS4 (field by field, IDA); (2) find the asset's
  TypeInfo on PS4 (the setter of `qword_CDF3198`, then `[asset+8]`) and match the record hashes against hashes of ReSkate's
  field names (needs the name hash function, not identified). Presets (Skate 3 etc.) only after (2).
- Step: start with (1): gravity / ollie height / flip speed, each one verified, a reset button; write asset float, call
  `refresh_block(core+0x418)` on the game thread.
- Test: Jump height ×1.5 → visibly higher ollies; reset → back to normal; no crash on map change.

## 13. Randomize on launch (rotating parks) — (b), not located

- ReSkate: `Extension/World/local_park_rotation.cpp`; PC `park_rotation.h`: park manager tick `0x88a2e0`, park context ctor
  `0x880290`, zone/park notify `0x888a70` (`(manager, NativeString* lot, NativeString* layout)`), manager pointer `0x71f8878`,
  vtable `0x60e0370`, context offset global `0x77dd848`; layouts per lot (`park_lots`) are data.
- Not found in IDA this session: no park-related strings in the eboot; the PC notify raises a graph event through a .bss
  descriptor (`0x147213258`) and the tick reads a settings class at a .bss TypeInfo (`0x14723a510`, fields `+0x95`, `+0x98`),
  so neither gives a direct string anchor. Next try: the tick's byte checks `+0x40..+0x43` with the `+0x95/+0x98` settings
  reads (shape search), or the context ctor's registered offset global.
- The whole PARKS tab (choosing a layout per lot) is missing on PS4, not only "Randomize": that is the real feature; randomize
  is ten lines once the notify works.
- Test (when built): with randomize on, two game launches give different layouts in the San Van park slots; log
  `park: load lot=… layout=…`.
