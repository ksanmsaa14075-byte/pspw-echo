# multiplayer: plan — feeding remote skaters through OrbiSkate's own relay (1.29)

Goal: show other players in a session using `backend/relay.go` (slot-addressed unreliable datagrams <= 1492 B, plugin API
`src/features/online/online.h`: `online_send` / `online_recv` / `online_slot`). Strategy = ReSkate's: **bypass the game's netcode**
(`multiplayer_game_netcode.md`), spawn a skater entity locally, write the received pose into its animation buffer every frame.

Read-only reverse of `tools/ida/eboot_129.i64` (2026-10-20, IDA 9.4). Offset `addr.h` = IDA ea - `0x400000`.
**Nothing here is validated on console.** Levels: `sûr` / `probable` / `à vérifier`.

## 1. Inventory: ReSkate function -> purpose -> `addr::` name -> PS4 1.29 status

PC addresses are `Engine/Game/Build/20260929/`. "Fiche" = file in `notes/re/`.

### A. Reading the local skater (ReSkate `capture_local`)

| ReSkate function | Purpose | `addr::` (PC) | PS4 1.29 | Fiche |
|---|---|---|---|---|
| skater animation component update | the hook where the pose is read (local) and written (remote) | `native_skater::animation_update` `0xf96b80` | **found** `rs_skater_anim_update` IDA `0xb9b6f0` (`0x79b6f0`), `sûr` | `multiplayer_skater_anim_update` |
| skater component type | tell which component is a skater's | `engine::skater_component_vtable` `0x6170410` | **found** `rs_skater_component_vtable` IDA `0xbc54dc8` (`0xb854dc8`), `sûr` | `multiplayer_skater_component` |
| component -> entity -> collection | find entity, world matrix | `read_native_skater_component` layout | **found by analysis**: comp `+0x18` = collection, `[collection]` = entity, `[entity+0x70]` = collection, same as PC, `probable` | `multiplayer_entity_transform` |
| root matrix read | local root transform | (`root_matrix`, no addr) | **found**: `[entity+0x70] + 0x10 + (byte[+9] + 2*byte[+0xa])*0x20`, `sûr` (read from the setter) | `multiplayer_entity_transform` |
| pose buffer layout (holder `+0xa8` -> rig `+0x78` -> header `[rig+0x20]` -> tagged table) | read the 395 bones (48 B each) | `engine::animation_count_getter` `0x11e5040`, `native_skater::pose_output_resolve` `0x12e2e50` | **found** the decode in `rs_skater_anim_update` and `rs_rig_set_bone_matrix` IDA `0x11d6640` (`0xdd6640`), `probable`; bone count = virtual call `def->vtable[0x90]`, address **not resolved** (virtual) | `multiplayer_rig_set_bone` |
| local client / player / entity chain | find the local skater without hooking | `engine::client_vtable`, `context_player_manager_offset`, `local_player_vtable`, `local_player_manager_vtable` | manager chain **found** (`dword_CC11A40`, vector `+0x4c8`), player -> entity link **not located**; not needed with the hook approach | `multiplayer_local_player` |
| board capture | board root + 16 bones | `board_entity_vtable`, `board_component_vtable`, `board_holder_vtable`, `board_from_component`, `board_animation_holder`, `board_render_pose` | **not searched** (out of budget) | |

### B. Writing a pose / placing the remote entity

| ReSkate function | Purpose | `addr::` (PC) | PS4 1.29 | Fiche |
|---|---|---|---|---|
| `write_bones` in the animation hook | overwrite scale/rotation/position of each bone after the native evaluation | (hook on `animation_update`) | **found**: same hook, bone stride `0x30` | `multiplayer_skater_anim_update` |
| `place_entity` | set the entity world matrix | `skater_entities::place_entity` `0x53ed70` (vtable `+0x158`) | **found**: vtable slot `+0x178`, code `rs_entity_set_world_transform` IDA `0x616b460` (`0x5d6b460`), `sûr` semantics, `à vérifier` which vtable is the skater's | `multiplayer_entity_transform` |
| `place_board`, `set_blueprint_transform`, `board_render_pose` hook | board placement and bones | `native_skater::*` | **not searched** | |

### C. Spawning / destroying (ReSkate `native_skater_spawn.cpp`)

| ReSkate function | Purpose | `addr::` (PC) | PS4 1.29 | Fiche |
|---|---|---|---|---|
| `descriptor_init` / `descriptor_destroy` | build the 0x190-byte creation descriptor | `skater_entities::descriptor_init` `0x2e90d90` / `descriptor_destroy` `0x4ca880` | **not found** (inlined clones with the same offsets at IDA `0x604dfa0`, `0x5f83dc0`, `0x8716207`, `à vérifier`) | `multiplayer_entity_spawn` |
| `create_entity` | create the entity from the blueprint | `skater_entities::create_entity` `0x2e93070` | **not found** | `multiplayer_entity_spawn` |
| `release_reference` | drop the temporary reference | `skater_entities::release_reference` `0x2b808d0` | **not found** | |
| `initialize_placement` | run entity lifecycle callbacks, bind components | `skater_entities::initialize_placement` `0x2f7d670` | **not found** | |
| `destroy_entity` (hooked) | destroy and forget | `skater_entities::destroy_entity` `0x2b689f0` | **inlined**; formula: `if !(byte[entity+0x29]&4): bus=[[entity+0x40]+8]; bus->vtable[0x20](bus, entity)`; bus slot address read at runtime | `multiplayer_entity_transform` |
| `find_source` (blueprint lookup) | get `CharacterBlueprint_Physics_Skater_RSP_CAS` and its parent bus | `engine::source_managers`, `client_skater_source_vtable`, `source_manager_vtable`, `context_partition_offset` | **not found** (EBX names not in the eboot) | `multiplayer_entity_spawn` |
| skater entity vtable | validate the entity class | `engine::skater_entity_vtable` `0x6087908` | **candidate** IDA `0xbd7be50` (202 slots) derived from `0xbf7c500`, `à vérifier` | `multiplayer_entity_spawn` |
| physics flags (no physics for a puppet) | `physics_c7_setter` + byte `+0xcb` | `skater_entities::physics_c7_setter` `0xf9cac0` / `physics_cb_setter` `0xf9d020` | flags located at component `+0xcf` / `+0xd3` (`+0xd3` inferred); setters **not found** (plain byte writes are the fallback) | `multiplayer_skater_component` |
| creation-ready gate / TLS check | `entity_creation_ready`, `tls_index` | `engine::entity_creation_ready`, `engine::tls_index` | **not searched**; PS4 rule instead: call from the `rs_client_update` hook | |

### D. Appearance / cosmetics

| ReSkate function | PS4 1.29 |
|---|---|
| `customization_component`, `set_customization_flag`, `source_apply_appearance`, `native_cosmetics::recipe_copy`, `cosmetic_component_vtable`, `cosmetics_manager` | **not searched**. Recipe plumbing already known in the project: `rs_recipe_body_assign`, `rs_card_recipe_set`, `rs_load_cosmetic` (`profile_cosmetic_loadouts.md`). |

### E. Not searched (later steps)

Collision capsules (`remote_collision.h`, FBPhysics; category strings `PhysicsCollisionCategory_RemoteSkater` / `RemoteCharacterProxy` exist),
audio (`native_audio.h`), VFX/props, name tags / indicators / party UI (`Hud/*`), `puppet_cost` (per-frame savings for puppets), replay
recorder. None is needed for a first visible remote skater.

### F. Session / protocol / codec

`Extension/Multiplayer/Net/*`, `Session/*`: pure ReSkate code (Steam transport). No game dependence: port the pose codec (`pose_codec.h`,
`pose_batch.h`, `delta_codec.cpp`; about 215-310 B per delta pose, one datagram) on top of `online_send` / `online_recv`.

## 2. Recommended hook points

1. **`rs_skater_anim_update`** (IDA `0xb9b6f0`, 17 safe prologue bytes): after the original returns, local skater (`[this+0x78] != 0`):
   read bones; remote skater (our spawned component): write bones. Engine thread. Fingerprint check of the first 17 bytes before hooking.
2. **`rs_client_update`** (existing hook, `runtime_client_tick.md`): the only place to call spawn/destroy functions (`CLAUDE.md` rule).
3. Entity transform: call vtable slot `+0x178` of the remote entity (no hook).
4. Destruction tracking: not hooked; poll the entity flags (`byte[+0x29] & 4`) or hook the bus vtable `+0x20` once its address is logged.

## 3. Risks

- All PS4 layouts are **PC +8 for the component** but PC for the entity collection; one wrong offset crashes the game. Every read/write must
  be preceded by fingerprint/vtable checks (`rs_skater_component_vtable` at `base + 0xb854dc8`) and abort the feature, never patch blind.
- Entity class, spawn functions and the physics-flag setters are unknown: the first remote skater is **blocked on resolving them** (probe below).
- Bone count 395 is the skeleton ReSkate measured; check it from the game (`def->vtable[0x90]`) and refuse other counts.
- Skater culling settings (`ClientMaxSkaterDrawCount`, `ClientSkaterCullingEnabled`) and `LiteSkater` may hide or alter remote puppets.
- Remote physics must be off before `initialize_placement`, otherwise `rs_skater_component_create` builds a core (`Spawn Skater Ground Check`).
- Frame budget: reading 395 bones per frame is cheap; writing happens every animation callback (ReSkate throttles native evaluation of far puppets).
- Level/skeleton mismatch between peers, slot lifetime vs level change, and our relay being unreliable (use pose deltas with periodic keyframes).
- Never touch EA/PSN; the whole feature talks only to our relay.

## 4. Proposed implementation order (each step ends with a console test)

| Step | Work | Console test |
|---|---|---|
| S0 | Observe-only probe: fingerprint then hook `rs_skater_anim_update`; log once per component: `[comp]` vs `base+0xb854dc8`, `[+0x78]`, `[+0xa8]`, rig `[holder+0x78]`, `[rig+0x20]` vs `def->vtable[0x90]` result, bone count, first/last bone, `entity=[[comp+0x18]]`, `[entity]`, `[entity+0x28]`, `[entity+0x40]`, `[[entity+0x70]]==entity`, root matrix. Also observe `rs_skater_component_factory` `0xbc52f0` and `rs_skater_component_create` `0xb99550` at level load with the `rbp` chain. | Load the Isle of Grom; paste the log. Confirms layouts and gives the creator addresses. |
| S1 | Resolve the creator chain offline in IDA from the logged return addresses: `create_entity`, `initialize_placement`, the skater source `create`, entity vtable, physics setters. New fiches `multiplayer_*`, then `src/build/ps4-1.29/addr.h`. | none |
| S2 | Local capture 20 Hz + port of `pose_codec` + send on the relay (`online_send`, broadcast); receive and decode only (log sizes, rate, decode errors). | Two consoles (or one console and a PC test client): log rate and loss. |
| S3 | Spawn one remote skater from `rs_client_update` (static pose at the local root + offset), physics flags set, then destroy on leave/level change. | Skater visible, no crash, no leftover on level exit. |
| S4 | Apply the received pose in the animation hook and the root via vtable `+0x178`. | Remote skater moves and animates. |
| S5 | Appearance (customization component, recipe sent by the peer). | Outfit matches. |
| S6 | Board entity and its 16 bones. | Board follows. |
| S7 | Collision capsules, audio, name tags, party UI, puppet cost savings. | one by one |

Next implementation step recommended: **S0** (observe-only probe); it needs no unknown address and unlocks S1.

## 5. Not verified

- Which vtable is the live skater entity (`0xbd7be50` is a candidate only).
- `animation_count_getter` as a function; bone counts of the live skater on 1.29.
- `+0xd3` physics flag B, `+0xcf` semantics, entity `+0x628` component cache (no store found), player -> entity link.
- That slot `+0x178` of the live skater entity is `rs_entity_set_world_transform` (true for 45 other vtables; the live one was not identified).
- Anything about the board, cosmetics, collision, audio.

## 6. S0 status

Implemented in `src/features/multiplayer/probe.c` (config keys `mp_probe`, `mp_probe_create`; sites `skater_anim_update`,
`skater_component_factory`, `skater_component_create` in `src/build/ps4-1.29/addr.h`, bytes re-read from the IDA database, vtable
slot `+0x140` of `0xb854dc8` checked to hold `0x79b6f0`). Observe-only; **not yet run on console**. Log lines start with `mp probe:`.
