// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

// Remote players' collision capsules (ReSkate Extension/Multiplayer/Remote/remote_collision.cpp). Config key `mp_collision`.

#ifdef __cplusplus
extern "C" {
#endif

// Client tick, after the remote skaters were spawned (game thread): places, switches on or off each slot's capsules.
void remote_collision_tick(void);
// The local skater has the game's party collision on (its core's switch): sent to the others with the board datagram.
int remote_collision_local_on(void);
const char *remote_collision_status(void);
// Noclip: the local skater core's capsule shape collides with nothing while `on`, its masks restored after (game thread). notes/re/skater_noclip.md
void rs_core_ghost(uint64_t core, int on);

#ifdef __cplusplus
}
#endif
