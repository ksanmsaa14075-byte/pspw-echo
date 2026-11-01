# Mission start (Update 1.29) — not found

- Reference: ReSkate `Extension/UI/Overlay/progression_menu.cpp` `missions`: no start either. The PC menu only switches
  a quest's saved state between done (5) and not done (0); the game replays a not-done quest on the next level load.
- Confidence: `à vérifier`. No address added to `src/build/`.

## What was found

In the 1.29 eboot the quest flow is driven by the server, through the gRPC-style service
`dingo.services.quests.game.v1.Quests`:

- string `activateQuests` RPC path at IDA `0xa5d5d39`, `trackQuests` at `0xa5d5e41`;
- reflected type name `ActivateQuestsRequest` at IDA `0xa5d501b`.

No local function that starts a quest without that RPC answer was identified. Starting a mission offline would need the
plugin to answer `activateQuests` locally (request and response layout, then the client code that applies the
response): not reversed.

## Plugin

PROGRESS > MISSIONS lists the 24 quest ids of `src/features/progression/quests.c` (`quest_ids`) and switches their saved
state (`quest_set_saved`, 5 done / 0 not done); `sync_quests` puts a not-done quest back to state 0 when its entity is
next seen. The "Start a mission" row stays NOT YET.
