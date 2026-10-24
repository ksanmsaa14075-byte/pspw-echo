// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Remote players' collision capsules (ReSkate Extension/Multiplayer/Remote/remote_collision.cpp). Config key `mp_collision`.

#ifdef __cplusplus
extern "C" {
#endif

// Client tick, after the remote skaters were spawned (game thread): places, switches on or off each slot's capsules.
void remote_collision_tick(void);
// The local skater has the game's party collision on (its core's switch): sent to the others with the board datagram.
int remote_collision_local_on(void);
const char *remote_collision_status(void);

#ifdef __cplusplus
}
#endif
