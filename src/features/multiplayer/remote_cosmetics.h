// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Remote skaters wear their player's outfit (ReSkate Extension/Multiplayer/Remote/native_cosmetics.cpp, cosmetics.h;
// notes/re/multiplayer_remote_cosmetics.md). Config key `mp_cosmetics` (needs mp_sync and mp_remote).
#include <stddef.h>
#include <stdint.h>

#define RS_COSMETICS_MAGIC 'C'       // the skater's outfit
#define RS_BOARD_COSMETICS_MAGIC 'K' // its skateboard's recipe (deck, trucks, wheels)

// From pose_sync_tick's receive loop: a datagram starting with RS_COSMETICS_MAGIC or RS_BOARD_COSMETICS_MAGIC from a session slot.
void remote_cosmetics_receive(int slot, const uint8_t *data, size_t len);
// From pose_sync_tick after the remote skaters were spawned (game thread): captures and sends the local outfit and board recipe,
// applies the received ones.
void remote_cosmetics_tick(void);
