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
| local client / player / entity chain | find the local skater without hooking | `engine::client_vtable`, `context_player_manager_offset`, `local_player_vtable`, `local_player_manager_vtable` | manager chain **found** (`dword_CC11A40`, vector `+0x4c8`), player -> entity link **not located** (S1); candidates `[entity+0xf8]` owner / scan of the player object: `à vérifier`, needs a probe | `multiplayer_local_player` |
| board capture | board root + 16 bones | `board_entity_vtable`, `board_component_vtable`, `board_holder_vtable`, `board_from_component`, `board_animation_holder`, `board_render_pose` | **not searched** (out of budget) | |

### B. Writing a pose / placing the remote entity

| ReSkate function | Purpose | `addr::` (PC) | PS4 1.29 | Fiche |
|---|---|---|---|---|
| `write_bones` in the animation hook | overwrite scale/rotation/position of each bone after the native evaluation | (hook on `animation_update`) | **found**: same hook, bone stride `0x30` | `multiplayer_skater_anim_update` |
| `place_entity` | set the entity world matrix | `skater_entities::place_entity` `0x53ed70` (vtable `+0x158`) | **found**: vtable slot `+0x178`, code `rs_entity_set_world_transform` IDA `0x616b460` (`0x5d6b460`), `sûr` semantics, `à vérifier` which vtable is the skater's | `multiplayer_entity_transform` |
| `place_board`, `set_blueprint_transform`, `board_render_pose` hook | board placement and bones | `native_skater::*` | **not searched** | |

### C. Spawning / destroying (ReSkate `native_skater_spawn.cpp`) — S1 done 2026-10-20 (static, IDA only)

| ReSkate function | Purpose | `addr::` (PC) | PS4 1.29 | Fiche |
|---|---|---|---|---|
| `descriptor_init` | build the 0x190-byte creation descriptor | `0x2e90d90` | **found** `rs_entity_descriptor_init` IDA `0x5f83d70` (`0x5b83d70`), **no matrix argument** (identity default, write `desc+0x40` after), `probable` | `multiplayer_entity_descriptor` |
| `descriptor_destroy` | release the descriptor | `0x4ca880` | **found** `rs_entity_descriptor_base_destroy` IDA `0x129ff40` (`0xe9ff40`), arg `desc+0x10`, `probable` | `multiplayer_entity_descriptor` |
| `create_entity` | create the entity from the blueprint | `0x2e93070` | **found** `rs_entity_create` IDA `0x5f7d7b0` (`0x5b7d7b0`, `rdi=result[3], rsi=desc, rdx=params[6]`) and core `rs_entity_create_core` `0x5f831d0` (`0x5b831d0`), `probable` | `multiplayer_entity_create` |
| `release_reference` | drop the retained bus | `0x2b808d0` | **found** `rs_bus_release` IDA `0x588e450` (`0x548e450`), `sûr` | `multiplayer_entity_destroy` |
| `initialize_placement` | run lifecycle callbacks, place | `0x2f7d670` | **no single function**: reproducible as `if !(u64[E+0x28]&8) { vt[0x90](E,&InitData); vt[0xd0](E,&InitData); }` then `vt[0x178](E,matrix)`; InitData layout from `rs_entity_init_collection` `0x6049ee0`, `probable` | `multiplayer_entity_init` |
| `destroy_entity` | destroy and forget | `0x2b689f0` | formula `mgr=[[E+0x40]+8]; if !(byte[E+0x29]&4) mgr->vt[0x20](mgr,E[,bus])`; slot address read at runtime (class of `mgr` not resolved), `probable` | `multiplayer_entity_destroy` |
| `find_source` (blueprint + parent bus) | get `CharacterBlueprint_Physics_Skater_RSP_CAS` and parent | `source_managers`, `client_skater_source_vtable`, ... | **not found statically** (EBX names not in the eboot): **capture at runtime** from the game's own skater creation (probe below) | `multiplayer_entity_create` |
| skater entity vtable | validate the entity class | `0x6087908` | **found** `0xbd7be50` (`0xbd7be50`): built by the skater type singleton `qword_CA25340` ctor `sub_1F9F620`; logged for all 7 entities, `sûr` | `multiplayer_entity_factory_chain` |
| physics flags (no physics for a puppet) | `physics_c7_setter` / `physics_cb_setter` | `0xf9cac0` / `0xf9d020` | `d3` (+0xd3) default 1 = no physics core (`sûr`, decompile of `0xb99550`), `cf` (+0xcf) = plain byte store, game itself uses `cf 1 d3 1` (logged); no setter functions | `multiplayer_skater_flags` |
| creation-ready gate / TLS check | `entity_creation_ready`, `tls_index` | | not searched; rule kept: call from the `rs_client_update` hook | |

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
| S1 | **DONE (static) 2026-10-20**, see section 7. Resolved from the logged callers: entity creation chain, descriptor init/destroy, create, release, init pair, entity class, flags. Not found: blueprint + parent bus (capture), manager destroy slot address, local player link. | none |
| S2 | Local capture 20 Hz + port of `pose_codec` + send on the relay (`online_send`, broadcast); receive and decode only (log sizes, rate, decode errors). | Two consoles (or one console and a PC test client): log rate and loss. |
| S3 | Spawn one remote skater from `rs_client_update` (static pose at the local root + offset), physics flags set, then destroy on leave/level change. | Skater visible, no crash, no leftover on level exit. |
| S4 | Apply the received pose in the animation hook and the root via vtable `+0x178`. | Remote skater moves and animates. |
| S5 | Appearance (customization component, recipe sent by the peer). | Outfit matches. |
| S6 | Board entity and its 16 bones. | Board follows. |
| S7 | Collision capsules, audio, name tags, party UI, puppet cost savings. | one by one |

Next implementation step recommended: **S1b** (observe-only capture probe, section 7); then S2.

## 5. Not verified

- Which vtable is the live skater entity (`0xbd7be50` is a candidate only).
- `animation_count_getter` as a function; bone counts of the live skater on 1.29.
- `+0xd3` physics flag B, `+0xcf` semantics, entity `+0x628` component cache (no store found), player -> entity link.
- That slot `+0x178` of the live skater entity is `rs_entity_set_world_transform` (true for 45 other vtables; the live one was not identified).
- Anything about the board, cosmetics, collision, audio.

## 6. S0 status

Implemented in `src/features/multiplayer/probe.c` (config keys `mp_probe`, `mp_probe_create`; sites `skater_anim_update`,
`skater_component_factory`, `skater_component_create` in `src/build/ps4-1.29/addr.h`, bytes re-read from the IDA database, vtable
slot `+0x140` of `0xb854dc8` checked to hold `0x79b6f0`). Observe-only. **Ran on console** (log `orbiskate.log`, lines `mp probe`): hook fine, 7 components, all vtable `base+0xb854dc8`, all entities vtable `0xbd7be50`, collection back-pointer ok, 395 bones, buffer decode right. Results used in section 7.

## 7. S1 status and concrete S3 design (2026-10-20, IDA only)

Fiches: `multiplayer_entity_create`, `multiplayer_entity_descriptor`, `multiplayer_entity_init`, `multiplayer_entity_destroy`,
`multiplayer_entity_factory_chain`, `multiplayer_skater_flags`. IDA names (all `rs_`, comments carry the PC `addr::`): `rs_entity_create`,
`rs_entity_create_core`, `rs_entity_descriptor_init` (function created at `0x5f83d70`), `rs_entity_descriptor_base_destroy`, `rs_bus_release`,
`rs_entity_init_*`, `rs_entity_type_create`, `rs_entity_component_create`, `rs_skater_entity_ctor`, `rs_skater_entity_type_singleton` (data).

| Item | Result | Confidence |
|---|---|---|
| creator chain walked from the logged callers | `rs_entity_type_create 0x592c3a0 -> rs_entity_component_create 0x592c730 -> ... -> rs_skater_component_factory`; entity built by `rs_skater_entity_ctor`; `rs_entity_create -> core -> rs_entity_instantiate_data -> type +8 -> +0x88` | `sûr` |
| create the entity | `rs_entity_create(result[3], desc, params[6])` | `probable` |
| descriptor | `rs_entity_descriptor_init`, `rs_entity_descriptor_base_destroy` | `probable` |
| release | `rs_bus_release(result[1])` | `sûr` |
| initialise + place | init pair + `vt[0x178]` | `probable` |
| destroy | manager vtable `+0x20` through `[[E+0x40]+8]` | `probable` (slot address unknown) |
| blueprint + parent bus | **not found statically** | capture required |
| local player's skater | **not found** | needs a probe |
| puppet flags | `d3=1` default; `cf=1` plain store | `sûr` / `probable` |
| `skater_component_create` chain | per-tick simulation job (`sub_B9A980 <- 0x6167190 <- 0x6169930 <- 0x1afaf60 <- 0x59c4620 "GameSimulation"`), not a spawn path | `sûr` |

### S3 design: spawn one remote skater from `rs_client_update` (game thread)

Prerequisite (captured once, by an observe-only hook on `rs_entity_create_core`, `addr.h` `0x5b831d0`, 20 safe bytes, see "probe" in
`multiplayer_entity_create.md`): `blueprint params[0..5]`, `a5` (r8), `parent_bus` (`desc[0x10]`) of any creation whose result has vtable `base+0xbd7be50`.
The game itself creates such skaters (6 of them in the logged menu session), so a capture is available long before a session starts.

```
// base = module base; every function pointer = base + addr::multiplayer::<name> (SysV)
alignas(32) u8 desc[0x190] = {0};
rs_entity_descriptor_init(0, desc, 0, parent_bus);        // 0x5b83d70   (rdx = 0)
memcpy(desc + 0x40, matrix64, 64);                         // identity was written by init
desc[0x151] = 0; *(u32*)(desc + 0x38) = 0xff; *(u64*)(desc + 0x158) = 0;   // already the defaults
u64 params[6]; memcpy(params, captured_params, 0x30);     // {blueprint, ...} as the game passed them
u64 result[3] = {0};
rs_entity_create(result, desc, params);                   // 0x5b7d7b0   (rdi, rsi, rdx)
if (result[1]) rs_bus_release(result[1]);                 // 0x548e450
rs_entity_descriptor_base_destroy(desc + 0x10);           // 0xe9ff40
E = result[0];                                             // check: *(void**)E == base+0xbd7be50, E != local, [E+0x20] == context, [E+0x28]&8 or init below
comp = collection scan for vtable base+0xb854dc8          // [[E+0x70]] == E, entries at +0x10+i*0x20 -> [entry+0x10]
*(u8*)(comp + 0xcf) = 1;  /* d3 stays 1 */                // before init, so no core is created
InitData id = {vtable: base+0xbf57830, +0x28: 1, +0x2c: 0x0101, rest 0};
if (!(*(u64*)(E+0x28) & 8)) { vt[0x90/8](E,&id); vt[0xd0/8](E,&id); }   // 0xa8 instead if flag 0x40
vt[0x178/8](E, matrix64);
```

Verifications to do after the call and before anything else (abort and log otherwise): `*(void**)E == base+0xbd7be50`, `[comp] == base+0xb854dc8`,
`[comp+0x78] == 0`, `[comp+0xd3] == 1`. If `rs_entity_create` returns 0, do nothing (no retry loop).

### S3 design: destroy

```
if (!(*(u8*)(E+0x29) & 4)) {
    owner = vt[0x58/8](E);                    // == [E+0x40]
    mgr   = *(void**)((u8*)owner + 8);
    (*(void(***)(void*,void*,void*))mgr)[0x20/8](mgr, E, owner);   // PC passes (mgr, E, owner); PS4 sites pass (mgr, E)
}
```
Call it from the same hook, never while the component's animation hook is running for that entity. Forget the pointer first (clear the table used by
the animation hook), as ReSkate does.

### Remaining unknowns after S1

1. The six `params` and `parent_bus` of a skater creation (capture; ReSkate's `{blueprint,0,0,0,0,0}` is `à vérifier` on PS4).
2. The `InitData` values `+0x28` / `+0x2c` for a skater (collection loop uses `1`/`0x0101`; creation-list loop `0`/`0x0101`; PC context dword/`1`).
3. Class of the bus manager and the real address of its destroy slot (`+0x20`); the exact 3rd argument.
4. How to identify the local player's skater among the entities; `[entity+0xf8]` is the best static hypothesis.
5. Whether a skater created this way gets its animation holder (`[comp+0xa8]`) filled by the init pair (PC: "allocating the blueprint leaves +0x628 and the
   animation holder empty" until `initialize_placement`); the S0 probe's checks on a freshly spawned component answer it.

### Next console probe (S1b, observe only, cheapest)

Add to `src/features/multiplayer/probe.c` (config `mp_probe_create`): a hook on `rs_entity_create_core` (`0x5b831d0`, 20 bytes) that, for results with vtable
`0xbd7be50`, logs the items in "Capture of the arguments" (`multiplayer_entity_create.md`) plus `[entity+0xf8]` and the vtable and slot `+0x20` of
`[[entity+0x40]+8]`; and, in the existing per-component dump, add `[entity+0xf8]`, `[comp+0x68]`, `[comp+0xcf]` and a scan of the first `0x200` bytes of the
local player object (the entry of the players vector with `u32[+0x40]==0`) for any qword equal to a logged entity. Test: boot to the hub, then enter the Isle of Grom, paste the log.

## 8. S1b status

Implemented in `src/features/multiplayer/probe.c`: hook on `rs_entity_create_core` (site `entity_create_core`, bytes re-read from IDA; logs only entities
whose vtable is `0xbd7be50`, `ADDR_MP_SKATER_ENTITY_VTABLE`), plus `[entity+0xf8]`, `[comp+0x68]` and the local-player scan in the per-component dump.
Same config keys (`mp_probe`, `mp_probe_create`). **Not yet run on console.**

## 9. S2 status

Implemented in `src/features/multiplayer/pose_sync.c` (config `mp_sync`, which also keeps the `online_selftest` room open instead of leaving after 4 s).
- Local skater = the skater component that has a physics core (`[comp+0x78] != 0`). From the S1b log: only the spawn at the world position got
  `core after 120b0cb9e0` from `rs_skater_component_create`; the menu/preview skaters at (1, -70, -5) stayed at 0. **Deduced, not validated**:
  the log line `pose sync: local skater component` and the root coordinates received by the second client will show it.
- Wire format and rate: see the comment at the top of `pose_sync.c` (20 Hz, key pose every 20 poses in 7 parts, deltas in one datagram).
  Host-side self check of the codec (key + delta roundtrip) runs at the first capture and logs `codec self check ok`.
- Receive: `pose_sync_tick()` from the client tick, counts datagrams, bytes and seq gaps per slot (slots 0..7), applies nothing to the game.
- One console test: `go run ./cmd/posebot https://api.orbiskate.interverti.fr` (in `backend/`) joins the console's room as a second player and prints
  the datagram rate. Expected: about 20 poses/s, each one datagram once the deltas are small.

## 10. S3/S4 status

Implemented in `src/features/multiplayer/pose_sync.c` (config `mp_remote`, needs `mp_sync`, `mp_probe`, `mp_probe_create`), from the game's own
skater spawn `rs_skater_source_spawn` (`multiplayer_remote_spawn.md`): one skater entity per present peer once a full pose (395 bones + root) was
received, spawned from the client tick; the animation hook places it at the received root (`vt[0x178]`) and writes rotations and positions;
destroyed when the peer leaves (bus slot `+0x20` after the ReSkate soundness checks). Menu: PLAYERS card on the ONLINE page. **Not yet run on console.**

## 11. Console status (2026-10-24)

Read in the log (`orbiskate.log`, 20:55, two consoles): login, session create, relay, host map published, 20 Hz poses without loss,
remote skater shown and moving, outfit applied (45/45). So S2 to S5 run on console.

Reported by the user after the later builds (two consoles): remote board shown and following (`validé console`), but with the local
player's deck design and the feet slightly through the deck; session objects, nametags (game FOV), session password and the PLAYERS
card work. Board design: board recipe now sent and applied (`multiplayer_remote_board.md`), `à vérifier`.

Still absent vs ReSkate: skater audio, voice chat, VFX, remote collision, native party/indicator HUD (PLAYERS card instead),
follow camera, puppet cost, board bones, map download.
