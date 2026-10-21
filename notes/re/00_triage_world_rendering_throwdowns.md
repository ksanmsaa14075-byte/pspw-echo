# Triage: ReSkate World/, Rendering/, Throwdowns/, ReplayKeyframes/ for the PS4 plugin (2026-10-21)

Source: file headers of `reference/ReSkate/Extension/{World,Rendering,Throwdowns,ReplayKeyframes}` (ReSkate v2.1.1).
Level: **deduced from the headers only**. No eboot equivalent searched yet, nothing here is `probable` or better.

## Port candidates (offline gameplay), by value

| Module | What it does | PS4 verdict |
|---|---|---|
| `Throwdowns/native_throwdowns` | Offline answers for the `throwdowns_v1` mode catalogue and the host lookup; fills missing strings (`ID_ACTIVITY_SKATE_TITLE`, `ID_ACTIVITY_SPOTBATTLE_DESC`) | Real offline gap if the PS4 throwdown menu is empty. Needs the hosted offline server flow: large. First step: console test (do S.K.A.T.E./Spot Battle start?) |
| `Throwdowns/skate_trick_rule`, `grouped_number`, `graph_throttle`, `throwdown_debug_text` | Rules and bug fixes layered on throwdowns | After `native_throwdowns` works |
| `ReplayKeyframes/*` | Smoothness slider for the replay editor camera (Hermite tangents) | Portable (math in `replay_curve`), needs the game's framing-track hook and an overlay slider. Settings file path becomes `/data/OrbiSkate/` |
| `Rendering/graphics_labels`, `local_graphics_controls` | Tier Manager labels and graphics options | Probably N/A: a console has no graphics tiers. To confirm that the PS4 menu has no such page |
| `World/local_world_controls`, `local_atmosphere_controls`, `local_population_controls`, `visual_environment` | Fog, sky, wind, population density sliders | Comfort. Needs hooks on 3 environment component constructors plus an overlay page. Later |
| `World/local_park_rotation`, `native_route_lookahead` | Park rotation, route lookahead | Check what offline needs; undecided |

## Not for phase 1

- Custom maps / mods (phase 3 and 4): `level_loading*`, `loading_screen`, `local_world_layers`, `physics_world_size`,
  `texture_handle_limit`, `spatial_cull_ids`, `native_entity_pages`, `world_pool_usage`, `light_table_guard`.
- Multiplayer (phase 2): `throwdown_relay`, `throwdown_wire`, `throwdown_lab`, `virtual_player_names`.
- PC-only: `Rendering/display_startup`, `replay_export` (uncapped frame rate; the PS4 is capped), `stack_check_report` (Windows fast fail),
  `shader_registry_guard`, `shader_permutation_guard`.
- PC crash guards, port only if the same crash shows on console: `load_error_guard`, `mesh_settings_guard`, `mesh_unload_guard`, `unload_guard`.

## Replay keyframes: search so far (IDA 1.29, 2026-10-21) — nothing found yet

Needed from the eboot: `session_rebuild`, `segment_build`, `slot_build`, `slot_unwrap`, the manager global (PC bytes in `Build/20260929/replay_keyframes.h`).
- Strings `ReplayKeyframes` (`0xa55d9a7`), `ReplayKeyframeType_CameraFraming` (`0xa58f3ca`), `ConceptFreeCameraKey` (`0xa69f060`) exist.
- `0x2102960` (xref of `ReplayKeyframes`) is the constructor of a data/settings class (vtable `0xbd8f290`, 3 other users
  `0x2102ce0/e10/f40`), not the key manager.
- Searching for the pi / 2 pi float constants of `slot_unwrap` finds thousands of functions: too noisy to identify it alone.
- Next: start from `ReplayCameraPreset_Free` / `ConceptFreeCameraKey` users, or match the segment layout (0x1e8 bytes, 4 slots of 0x60).
Confidence of everything above: `à vérifier`.
