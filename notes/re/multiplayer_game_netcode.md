# multiplayer: the game's own online stack — reuse or bypass? — 1.29

- Question: can OrbiSkate feed remote players through skate.'s own netcode, or must it bypass it like ReSkate does?
- Tool: IDA 9.4 MCP (strings, xrefs), plus the earlier console-validated notes `runtime_client_tick.md` (1.25 Ghidra addresses) and
  `travel_matchmaker_probe.md`. Offset `addr.h` = IDA ea - `0x400000`.

## What the eboot contains (1.29 strings, IDA ea)

| Evidence | Where | Meaning |
|---|---|---|
| `Platform/Nucleus/Amp/Blaze auth data is missing`, matchmaker singleton `qword_CA271A0`, error texts "Session timed out/was cancelled/terminated...", "No Dedicated Game Server found" | `travel_matchmaker_probe.md` | EA Blaze matchmaking to a **dedicated game server**. |
| client state machine `Starting server -> Waiting for server -> ... -> Loading level -> Waiting for link -> Level active`, "hosted" local server on `127.0.0.1:port`, `connection->vtable[+0x48]` = status | `runtime_client_tick.md` | Even offline, the game runs a **server and a client in the same process** and connects them over a socket. |
| client/server **ghost managers**, baseline handshake (`0x374c6ead`, `0x29a75d1a`), `ClientState_WaitingForBaseline`, `ShareBaselinesAcrossConnections`, `EntityCreatorType_Ghost` (`0xa662800`) | notes + strings | Frostbite ghost replication: entities are created on the client from server ghost messages. |
| `ReplicatedSkaterState_Offboard/OffboardInAir/OnBoard/OnBoardInAir/Grinding/WipingOut` (`0xa49b0c5..`), `ReplicatedSkaterGesturePhase_*`, `ReplicatedSkaterBoneFidelity_Extreme/Ultra/High/Med/Low` (`0xa49b211..`), `ReplicateSkaterConstants_BoneCount` (`0xa49b0a2`) | strings (enum name tables, e.g. `sub_D5F1A0`) | The game replicates skater state and **skeleton bones at several fidelity levels**. |
| `AnimationSkaterClient` / `Server` / `Shared` / `Common` (`0xa48e990`, `0xa499ac0`, `0xa49a580`, `0xa495401`) | strings (type descriptors) | Client/server split of the skater animation. |
| `SkaterEcsInteropComponentType_FullSkater/LiteSkater` (`0xa49c079`), `ForceLiteSkater` (`0xa59a2d4`), `EnableGhostSkatersPrototype` (`0xa59b799`), `AllowClientExternalSkaterVisibilityControl` (`0xa59b7e5`), `ClientMaxSkaterDrawCount` / `ClientSkaterCullingEnabled` (`0xa59c370`, `0xa59c389`) | strings (settings records) | A "lite" skater exists for far/remote players, and the client culls skaters. |
| `OtherPlayerNetwork` (`0xa58aa8d`), `RemotePlayer`, `SubRealm_RemotePlayer`, `PhysicsCollisionCategory_RemoteSkater` / `RemoteCharacterProxy` | strings | Remote-player concepts (collision categories, UI). |
| net message `SpawnLocalSkater(ClientNum)` (struct at `qword_CA89710`, string `0xa591f03`) | static init at `0x2efbc4a` | server -> client "create your skater". |

## Decision — recommendation: **bypass, like ReSkate**

- Reusing the game's replication would mean playing the role of the **dedicated server** of the Frostbite ghost protocol
  (baselines, ghost ids, delta compression, reliability, connection handshake over the game's socket) or injecting ghost messages into
  the in-process loopback connection. Neither format is documented here; the baseline handshake alone already blocked the 1.25 offline load (`runtime_client_tick.md`).
  Also, any real EA service call is forbidden (`CLAUDE.md`: never contact EA/PSN), and the real flow goes through Blaze.
- ReSkate's route needs only: a skater entity spawned locally, the pose written into its animation buffer each frame, its transform set.
  All of it is local engine state; the network is entirely our own (`backend/relay.go`, slot-addressed unreliable datagrams <= 1492 B).
  ReSkate's compact pose is about 215-310 bytes per delta pose (`Net/pose_codec.h`), so a skater fits in one datagram.
- What can still be reused from the game: its **matchmaker/session UI state** (menus, `matchmaker singleton qword_CA271A0`: states, busy byte `+0x1a`)
  to show an "online" menu, but not for entity replication. The `LiteSkater` / `ForceLiteSkater` mechanism is a lead for a cheaper remote skater
  (not investigated).

Confidence: `probable` (decision), `sûr` (the strings exist at the listed addresses). The in-process hosted server is documented only from the 1.25
console logs in `runtime_client_tick.md`; not re-checked on 1.29.
