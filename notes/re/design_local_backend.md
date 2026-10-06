# Design note: local backend (phase 1)

Status: design only, no plugin code yet. Built from the PS4 1.25 mappings in `notes/re/`.
All addresses are Ghidra addresses (`0x1000000` + vaddr) with their confidence in the cited notes.

## 1. The recurring pattern

Every online-backed game system seen so far follows the same shape:

```
request()                         real function, few callers (often a Flow native)
  backend = [backend_services 0x0d1a41e8]           null → silently skip
  svc     = rs_backend_get_progression_service(backend)   (lookup in backend+0x490)
  AMP gRPC client (0x03ca…/0x03e2…), callback = on_response
on_response(err, data, &mgr)      real function (the callback)
  if err.code == 0:
     fill native cache (vector / hash map) from data
     mgr[ready] = 1                ← single byte flag
readers                            ready test **inlined** at N sites (Clang), plus a few real query functions
```

On PS4, `OnlineEnabled` is constant-folded to true and the backend services are always registered
(`global_offline_online_enabled.md`). So offline, the requests are sent, never succeed, and the ready flags stay 0.
Because the readers are inlined, **the hook point is the request (or the callback), never the readers**.

## 2. Services found so far

| Service | Request (hook point) | Callback / consumer | Ready flag | Inlined readers | Query functions | Note |
|---|---|---|---|---|---|---|
| Entitlements (manager) | `rs_entitlements_request` `0x02ef4530` | `rs_entitlements_on_response` `0x02f13680` | `mgr+0x220` | 5 | `rs_has_entitlement` `0x02ef52c0` (sorted 16-B keys `+0x1e0/+0x1e8`, Murmur3 x64_128) | `profile_entitlements.md` |
| Play-event history | `rs_play_event_load` `0x02f91350` (from Flow `0x02f2ad00`) | `rs_play_event_on_load` `0x02fa2950` (complete_load+cache inlined) | `mgr+0xb8` | 7 | event map `mgr+0x58` (djb2), `rs_apply_onboarding` consumer | `profile_play_events.md` |
| Play-event send | `rs_play_event_send` `0x02f90cb0` | `rs_progression_dispatch` `0x03ca4730` | — | — | — | `progression_service_guard.md` |
| CheckUsersEntitlements (fixed stops) | `rs_check_entitlements` `0x02dcf2c0` | builder `0x03e25230`, response `0x03e27ca0` | promise/future | — | — | `progression_check_entitlements.md` |
| Character loadout (async prepare) | `rs_flow_async_prepare_character` `0x02ef0480` | inlined success at `0x02ef04d4` | promise | — | — | `global_offline_online_enabled.md` |
| Onboarding (consumer of play events) | `rs_register_onboarding` `0x02f28990` | `rs_apply_onboarding` `0x02f2c410` | — | — | — | `profile_onboarding_starter.md` |
| Starter loadout | (expression `InitRecipeTemplates`, not mapped) | `rs_init_starter_loadout` `0x04121630` | — | — | — | `profile_onboarding_starter.md` |

Still to map with the same pattern (inventory entries 9–14): user values / gameplay settings, cosmetics, missions,
neighborhoods, challenges, rip score, news, player card, objects/placements.

## 3. Common module: `src/features/offline/local_backend` (proposal)

### 3.1 Shared native helpers (one place, no per-service copies)

- **Addresses**: only through `addr::<zone>::<name>` (`src/build/ps4-<ver>/`), each with its byte check. A failing check disables
  that one service and logs it (CLAUDE.md rule).
- **Context access**: TLS level context (`fs:[-0x430]`, init flag `fs:[-0x428]`), and system lookup
  `sys = ctx + [system_offset]` with its presence byte. Known offsets: onboarding `0x0d1702b0` (`+0x90`), play events
  `0x0d184828` (`+0xc0`), entitlements `0x0d168dd0` (`+0x238`). Plus globals: `backend_services` `0x0d1a41e8`,
  `client_game_manager` `0x0d1b2348`, `loadout_manager` `0x0d1afa40`.
- **Native values**:
  - `NativeString` (16-B SSO + allocator, `profile_play_events.md`);
  - success `Error` (text = empty-string sentinel `0x0d0aee48`, timestamp, 16 B, code `+0x20` = 0);
  - game allocator `0x02241e30(arena, size, align, tag)`.
  Same layouts as ReSkate's `Engine/Game/Abi/`. Port them, do not re-invent them.
- **Manager validation**: per service, a vtable compare (e.g. play events `0x0c5fc5c8`) plus field sanity checks,
  like ReSkate's `valid_manager`.

### 3.2 Service adapter interface

Each service implements a small adapter, registered in one table:

```
name                 "entitlements", "play_events", ...
request_hook         address + expected bytes of the request function
validate(mgr)        vtable / field checks
fill(mgr, store)     write the native cache from the profile, preferably by calling the game's own consumer
                     (on_response / on_load) with a success Error and natively-laid-out data
ready_offset         byte set to 1 after fill (0x220, 0xb8, ...), when the consumer does not set it itself
record(mgr, args)    optional: write-back hook (send, set_bool, save loadout, ...) → store
```

The common module installs one hook per `request_hook`. On call: validate → `fill` → set ready → return without the RPC.
**Order matters**: the flag is reset by each manager constructor (per level context), so filling at request time
(not once at boot) is the robust choice. Seen so far: the PS4 play-event constructor `0x02f91cc0` resets `+0xb8`, and the PC entitlement constructor resets `+0x220` (PS4 one not located).

### 3.3 Storage

One `Store` = the ReSkate SQLite profile (`profile_storage_format.md`), shared by all adapters, so files stay
PC-compatible. Adapters read snapshots and write through `record`. No per-service files.

### 3.4 Policy

- Offline mode is the only mode in phase 1: adapters never forward to the RPC. Phase 2 can switch an adapter
  to "forward" per service.
- Never touch the readers. Never patch the ready flags blindly outside an adapter.
- Every adapter logs its activation, its byte-check result and each `fill` (ReSkate's JSON event style).

## 4. Alternative considered: fake transport

All requests go through the AMP gRPC client with method paths such as
`/dingo.services.progression.game.v1.Progression/getPlayEvents` (`checkUsersEntitlements`, `sendPlayEvents`, …).
Answering at that layer would cover every service generically. It is also what phase 2 (ReSkateServer) needs.
Cost: building protobuf responses, and the generated client code is spread over many functions (`0x03ca…`, `0x03e2…`).
**Decision for phase 1:** per-service adapters at manager level (proven by ReSkate PC, smaller surface). Keep the
transport layer for phase 2.

## 5. Open questions (console needed)

- Does PS4 1.25 even block at boot without these adapters, and where? A plain offline boot log decides the order of work.
- Is the starter loadout needed if the expression hook is not ported (#7)?
- Is the session-failure dialog shown at all on PS4 (#6)?
