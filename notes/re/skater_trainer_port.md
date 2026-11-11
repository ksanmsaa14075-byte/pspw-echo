# Trainer port audit (2026-11-11) — what exists, what is blocked

Reference: `reference/ReSkate/Extension/Trainer/` (`trainer.cpp`, `trainer_page.cpp`, `trainer_presets.cpp`, `trainer_waypoint.cpp`, `trainer_jump.cpp`).
IDA MCP: the session's calls were refused by the permission layer (auto mode: "a hook changed the call's input"), so **no new
address was looked up and none was added to `src/build/`**. Everything below that needs one is NOT YET.

## Done, no new address (all `written, untested`)
- **Practice markers per map** (`trainer.cpp` marker save/go/clear/slot, 5 slots): `src/features/skater/skater_api.c`. The map is the
  game's current LevelDescription (`ADDR_CLIENT_DESCRIPTION` +0x20 lm_level, else +0x10 asset: the same strings `placements.c` reads),
  read on the game thread in `pos_tick`. Kept in `/data/OrbiSkate/markers.txt` (`slot x y z map`, 16 maps). The old single "spot"
  (`rs_skater_spot*`, console `tp set` / `tp spot`, return after a bail) is now the selected slot of the current map.
  Menu: SANDBOX > PRACTICE > MARKERS (slot stepper, SAVE HERE / GO THERE / CLEAR). Not ported: the controller shortcut (LB+RB+D-pad), `trainer.json` map spots.
- **Jump read-out** (`trainer.cpp` `finish_jump`, `Jump`): `src/features/skater/speed_hud.c`, from the position and transform of each tick
  (no game call): takeoff speed and angle, air time, height, distance (+ best), drop, landing speed, spin, flip. The takeoff velocity is
  the tick-difference velocity of the tick the physics state enters 200/201; the landing speed is the previous tick's (as ReSkate).
  A jump under 0.25 s is dropped (as ReSkate). Not ported: board turn (needs the body angular velocity, `client_source::debug_noclip_bodies`),
  CSV telemetry. Velocities use process time, so under the game-speed slow motion they read low. Shown in SANDBOX > MAP & HUD
  (needs the `speed_hud` switch). Added `rs_skater_transform()` (the tick's 16 floats).

## Blocked (no proven address)
- **Pause-map waypoint** (`trainer_waypoint.cpp`): needs the map POI manager global and its vtable, `model_record` and `model_type`
  (ReSkate `native_party.h` `model_record 0x1915650`, `model_type 0x1917d70`, `map_manager 0x71f4258`, `map_manager_vtable 0x60d21a8`,
  `map_poi_type 0x724d3d0`), the native model API (`value`, `lock`, `unlock`, `Engine/Game/Abi/native_data.h`) and the POI layout
  (kind at +404 = `DingoMapPOIType_Waypoint` 3, world matrix at +0). None is located on the console. Work to do with IDA: find the map
  POI registry via the pause-map strings (`ui_pause_tabs.md`), prove each function, one fiche per address, then a read-only walk from
  `client_tick` (game thread) feeding `rs_skater_teleport`. The "onto the surface" part also needs a ray cast (not found).
- **Physics presets and dials**: names are not in the eboot, see `skater_physics_tuning.md` (2026-11-11 section) for the routes.
- **Trick heights / jump trainer launches** (`trainer_jump.cpp`: no comply, boneless, flip speed, pop out of a manual or grind):
  hooks the game's jump-trajectory setter (PC `0x4752aa0`, call sites `0x482f646`, `0x47691f8`, `0x4824f7f`; `launches.h`). Console
  equivalents not located. Also `trainer_gamestate.cpp` / `trainer_classes.cpp` (data classes found by a memory scan, defaults
  from EBX names) have the same names problem as the dials.
