# World population: traffic and pedestrians (1.29) — confidence `probable`, not tested on console

User report (2026-10-23): no NPCs and no cars in San Van since the move to 1.29; both were there in 1.25 / 1.00.

- Reference: `Extension/World/local_population_controls.{h,cpp}` (`population_enable<Kind>`, `update_population_controls`),
  `Engine/Game/Build/20260929/population.h` (`managers` PC `0x76103f0`, `manager_vtable` PC `0x64391a0`),
  `Engine/Game/Build/20260929/world_controls.h` `world_control_sites[13]` / `[14]` (PC `0x32b69d0`, `0x32b6270`).
- Plugin: `src/features/world/population.c` (`population=1`), called from the client tick maintenance pass.
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`).

## Addresses

| Item | IDA ea | `addr.h` | Evidence |
|---|---|---|---|
| `rs_population_enable_traffic` | `0x674b030` | site `population_enable_traffic` `0x634b030` | the only function of under 0x30 bytes that stores a byte at `+0x150`: `486306 488d0d366a5006 488b04c1 4885c0 7409 0fb60f 888850010000 c3` = `managers[*realm]->+0x150 = *enabled`. PC `0x32b69d0` does the same (`88 8a 50 01 00 00`) |
| `rs_population_enable_pedestrians` | `0x674b080` | site `population_enable_pedestrians` `0x634b080` | same shape with `+0x151` (PC `0x32b6270`, `+0x151`) |
| `rs_population_managers` | `0xcc51a70` | `ADDR_POPULATION_MANAGERS` `0xc851a70` | `lea rcx` target of both functions; written `managers[realm] = obj` in `rs_population_system_create`, cleared in the destructor |
| `rs_population_manager_vtable` | `0xc03d840` | `ADDR_POPULATION_MANAGER_VTABLE` `0xbc3d840` | stored at `[obj]` by `rs_population_system_create` (`0x670b2bc lea rax, …; mov [r15], rax`) and by the destructor `0x66a5280` |
| realm field | — | `ADDR_POPULATION_REALM` `0x08` | `mov [r15+8], r14d` (realm 0 or 1), as ReSkate's `population_identity` (`manager + 8 == realm`) |

First 16 bytes, `rs_population_enable_traffic`: `48 63 06 48 8d 0d 36 6a 50 06 48 8b 04 c1 48 85`.

The PS4 functions take pointers (`movsxd rax, dword [rsi]`, `movzx ecx, byte [rdi]`): `(const bool *enabled, const int32 *realm)`;
PC passes the values. The natives' rows are at `0xc6e94e0..0xc6e9568` (wrappers `0x674b000` / `0x674b050`, args `Enabled`, `Realm`,
type `TrafficSystemConfig` `0xc045c70`); the native names are hashed. **No code xref** to either function: only script graphs set them.

## Why the switches stay off

`rs_population_system_create` (`0x670afa0`, 352-byte object) zeroes `+0x14f..+0x152` (`0x670b38d mov dword ptr [r15+14Fh], 0`):
traffic, pedestrians and running all start at 0. Deduced: if the graph that calls the natives does not run offline, the
population never starts. Not proven which graph it is, nor why it ran in 1.25 (version difference, not looked at in the 1.25 base).

## Plugin behaviour

In a level (`g_world_ready`): for realm 0 and 1, the manager is accepted only if `[m] == vtable` and `m+8 == realm`. The
switches are logged once (`population: realm R manager … traffic T pedestrians P running N`), left alone for 5 s, then set to 1
(as ReSkate at its default choice: `desired = realm == 1 || choice != 0`). Each write is logged (8 lines at most): repeated
lines mean the game turns them off again.

## What the first run must tell

- No `population: realm` line: no manager in that realm (or vtable/realm mismatch).
- `traffic 0 pedestrians 0` before the write, then cars/pedestrians appear: cause confirmed.
- Written but still empty: the switches are not enough (config `+0x108` TrafficSystemConfig missing, or `running +0x152` = 0).

## Run of 2026-10-23 (CI build of d595752) — read in the log

- +43553 ms: both realms `traffic 0 pedestrians 0 running 1`, config `0x0`, no actors.
- +53357 ms (after `loadouts: load 'default'`): both realms `traffic 1 pedestrians 1` **set by the game itself** (no
  `written` line), config `0x10113c0d30` (same object for both realms), densities `25.0, 75, 15, 35.0, 300`.
  Server realm (1): `cars 75 pedestrians 300`; client realm (0): `cars 0 pedestrians 0`. User: still no cars nor NPCs.
- Deduced: the switches are not the cause. The server vectors hold exactly the config maximums (75, 300), so they may be
  pools rather than live actors. The client realm never gets any: either nothing is spawned, or the server's actors do not
  reach the client. Next: what fills `+0xa8`/`+0xe8` in each realm, and what 1.25 did differently.

## LivingWorldSettings (static, IDA) — confidence `probable`

- `rs_LivingWorldSettings_type` IDA `0xcc5e3b0` (`addr.h` `ADDR_LIVING_WORLD_SETTINGS_TYPE` `0xc85e3b0`): set by the static
  initializer `sub_680AE30` (`0x680aec4 mov cs:qword_CC5E3B0, rax` with `lea rax, 0xc6f3460`), just before the string
  `"LivingWorldSettings"`. Data `0xc6f3460`: hash `0x7c0a059e`, size `0x78`, 20 fields, record array `0xc04f0e0`.
  Looked up by `rs_population_system_create` (`lea rsi, qword_CC5E3B0` `0x670b11c`), cache `0xca31db8`.
- Fields (name from the registration order, offset from the record): NavSystemBridgeRealm `+0x40`, AIBuildKitSystemRealm
  `+0x4c`, SkatersAuthority `+0x60`, VehiclesAuthority `+0x38`, PedestriansAuthority `+0x68` (all enum `0xc602e28`),
  MaxBuildKitSpawnedActors `+0x64`, MaxVehiclesSpawnedPerFrame `+0x48`, NumClientVehicleEntityContainers `+0x50`,
  NumServerVehicleEntityContainers `+0x58`, NumServerPedestrianEntityContainers `+0x54`, MaxVehicles `+0x5c`,
  MaxPedestrians `+0x6c`, SpawnSpread `+0x30`, PedestrianRecipeAllowList `+0x20`, DenyList `+0x28`.
- `rs_population_system_create` creates two sub-systems only in the realm given by NavSystemBridgeRealm / AIBuildKitSystemRealm
  (or 2 = both).
- `rs_population_server_spawn` IDA `0x66c86c0`: runs only in the server context (hash `0x98bdf455`), walks the
  manager's `+0xa8` vehicles and spawns while running (`+0x152`) and `VehiclesAuthority == manager realm`. With the run
  above (server `cars 75`): **the server spawns the vehicles**; what is missing is on the client side (replication or
  client entity containers). Probe added: `population: LivingWorldSettings …` once per level.

## Run of 2026-10-23, second (CI build of 3fbfb1a) — read in the log

`LivingWorldSettings`: NavSystemBridgeRealm 0, AIBuildKitSystemRealm 0, SkatersAuthority 0, VehiclesAuthority 1,
PedestriansAuthority 1, containers 1/1/1, MaxVehicles 1000, MaxPedestrians 1000. Server realm cars 41 at +55.1 s, 75 at
+56.2 s, pedestrians 300; client realm 0. Deduced: the server spawns live vehicles; they never reach the client. Next probe
(`63c7eec`): client ghost census 10 s after the server has cars (`probe_pending_ghosts`).

## Run of 2026-10-23, third (build acca3a8, multiplayer probes, pose sync and online off)

Still no cars nor pedestrians (user). Census at +63.9 s: server cars 75 pedestrians 300, client ghosts 247, none pending.
Deduced: the multiplayer/online features are not the cause. The histogram by `+0x94` is useless: every ghost has its own
value (an id, not a type), the 32 slots filled with count 1. 247 < 375: the server's actors are probably not ghosted to the
client at all. Open: how the server's population reaches the client (ghosts or another path), not found yet.

## Run of 2026-10-23, fourth (build 45d6d01): replication works, the population is never near anyone

- Census every 30 s: server cars 75 pedestrians 300 throughout; server ghost manager: 0 connection waiting for baseline,
  **1 with baseline**; client ghosts 247 → 249 → 255 (new ghosts do arrive after the baseline).
- Vector entries are handles, not pointers: cars `0x2403000001…`, pedestrians `0x40000000000000xx` (bit 62 set on all
  300: deduced "virtual", never materialized).
- Every skater entity the game created (mp probe, 5 of them) has descriptor context `0x102e3fe450` = the client context;
  **none in the server context**. Deduced, not proven: the server has no skater for the local player, so the population
  has no one to materialize around and nothing in relevance to ghost. Next: where the server spawns the player's skater
  (server-side player join on level load), and whether the BAM load path skips it.

Correction (IDA, same day): bit 62 marks an **entity-registry handle**, not a virtual actor. `sub_66A5D00`, `sub_66939C0`,
`sub_6693D00` resolve it through `qword_C8FC200` (slot = `[reg+0x20] + 320 * (handle & [reg+0x10])`, `{handle, entity}`):
the 300 pedestrians are real server entities. Probe `5th run`: positions through the registry, and the player manager of
both realm contexts (`[IDA 0xc9ffbc0 + 8 * realm]`, the table rs_population_system_create reads).

## Run of 2026-10-23, fifth (build 94afd55) — read in the log

- Server player list (`+0xc8`): realm 1 `players 1`, first `0x10f23de830`, bot 0, spectator 0, **ready 1**. Realm 0 (client)
  `players 1`, ready 0. The "no server player" hypothesis is wrong: the server has a ready player for the connection.
- Server pedestrians are real entities spread over the whole city (`544.8 194.4 998.1`, `-23.1 207.8 1596.1`,
  `-101.7 196.7 1231.6`, `548.2 212.5 1670.6`; the player spawns near `627 199 1062`). Server cars: handles without a
  transform collection.
- Census #0..#3: `server phase 0`, 1 connection with baseline, `send now` constant (`69540765344`), client ghost `+0x7c80` 0.
- Deduced, not proven: the population is spread as if the server had no viewer position for the player, and nothing of
  it is sent to the client. Open: what gives the server player its position (server-side skater, view message).

## Relevance mask (IDA, 2026-10-23) — confidence `probable`

`sub_605D850` (server ghost send, builds message `0x29a75d1a`) and `sub_6060940` (batched send) walk the ghosts; for each
one they copy its relevance component from the entity world (`qword_CC7FE48`, component array `[world+0x4a0]`, index
`[world+0x500] + 8*h + 4`, 0x40-byte entries) and send it only if bit `player_index` is set, `player_index` =
`u16 [[conn+0x660]+0xd9c]` (≤ `0x13f`, 320 players):

| Site | IDA ea | Offset | Bytes |
|---|---|---|---|
| `ADDR_GHOST_RELEVANCE_SEND` | `0x605da42` | `0x5c5da42` | `48 0f a3 c1` bt rcx, rax / `73 28` jnb |
| `ADDR_GHOST_RELEVANCE_BATCH` | `0x6060bf3` | `0x5c60bf3` | `48 0f a3 c1` bt rcx, rax / `73 a3` jnb |

Deduced (not proven): the cars and pedestrians never get the local player's bit offline, so only ~250 level ghosts reach
the client. `sub_5A60A20` (same mask, filters a connection list) is a different path (events), left alone.

Patch `population_all_ghosts=1` (default on, user request): both `jnb` → `90 90`, every ghost is sent to the connection.
Risk: the whole city's population (75 cars, 300 pedestrians) reaches the client at once. The writer of the mask is not found.
Not validated on console.

## Closed (2026-10-23)

Run of 714cded: still no cars nor pedestrians. User found EA's patch notes: "Moving vehicles and pedestrians have been
disabled on PlayStation 4 and Xbox One to aid performance on these platforms." Disabled on purpose by EA, not an offline
bug. `population=0`, `population_all_ghosts=0`; work dropped.

## Run of 2026-10-29 and `population_off_base` — `probable`, nothing tested on a Slim/Fat yet

`population_probe` (read only) at +56.8 s: both realms `traffic 1 pedestrians 1` set by the game; server realm 75 cars and 300
pedestrians (real entities, positions across the city), client realm 0 and no ghost reaches it (four censuses, `+0x7c80 = 0`). The
user hears whistles and skateboard noises at San Van: deduced to come from the invisible server pedestrians, not proven.
Fix on a PS4 Slim/Fat (`sceKernelIsNeoMode() != 1`), `population_off_base=1`: the 6-byte store `88 88 50 01 00 00` /
`88 88 51 01 00 00` at +22 of `population_enable_traffic` / `_pedestrians` (bytes checked by `apply_patch`) becomes NOPs, so the
switches stay at 0 and the server never spawns. Pro and PS5 (neo mode) keep the game's behaviour. The log line
`population: console PS4 Slim / Fat` or `PS4 Pro / PS5 (neo mode)` says which was detected.

## Review 2026-11-04 (notes only, no new IDA query, no code change)

Why no car or pedestrian ever shows, from the runs above: (1) the manager switches are not the cause (the game sets them itself, 75 cars
and 300 pedestrians exist as real entities in the server realm); (2) replication works (client ghosts arrive) but none of the population
reaches realm 0, even with the relevance bit forced (`population_all_ghosts`, no effect); (3) EA's patch notes state moving vehicles and
pedestrians were disabled on PS4 / Xbox One for performance. Deduced, not proven: the client side of the population (client entity
containers / the spawn path realm 0 runs) is compiled out or gated by a platform check in the console build, so nothing can be fixed from
the plugin switches. The cause is not proven to the instruction level; no code is changed. Open: find the platform gate in the
client-realm materialisation (xrefs of `rs_population_manager_vtable` slots writing `+0xa8` in realm 0) if this is ever picked up again.
