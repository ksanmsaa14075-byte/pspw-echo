// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// A skateboard under each remote skater, made the way the game's ClientSkateboardSource makes one and placed at the board root the
// peer sends (ReSkate Extension/Multiplayer/Remote/native_skater_spawn.cpp show_board / native_skater.cpp place_board;
// notes/re/multiplayer_remote_board.md). Under config key `mp_remote`.
#include <stddef.h>
#include <stdint.h>

#define RS_BOARD_MAGIC 'B'

// plugin_load: hooks the board render pose (the remote boards' bones). Under mp_remote and mp_sync.
void hook_remote_board(void);
// From the entity_create_core probe hook: the game created an entity (only board entities are remembered).
void remote_board_note_creation(uint64_t entity, uint64_t desc, const uint64_t *params);
// From pose_sync_capture, each time a pose was sent (local skater component, game thread): sends the local board's root.
void remote_board_send(uint64_t skater_component, unsigned seq);
// From pose_sync_tick's receive loop: a datagram starting with RS_BOARD_MAGIC from a session slot.
void remote_board_receive(int slot, const uint8_t *data, size_t len);
// From the client tick, once slot's remote skater exists: makes its board when a board root has arrived.
void remote_board_tick(int slot, uint64_t remote_skater, uint64_t local_skater);
// The local skater's skateboard entity, 0 if none (game thread).
uint64_t remote_board_local(void);
// slot's remote skateboard entity, 0 if none.
uint64_t remote_board_entity(int slot);
// slot's last received board world matrix (1) and whether that player has the game's party collision on; 0 if none yet.
int remote_board_root(int slot, float m[16], int *collision);
// From the remote skater's animation hook: places its board at the last received root.
void remote_board_apply(int slot);
// Client tick: the remote skater goes away. `destroy` 0 when the level already took its entities.
void remote_board_remove(int slot, const char *why, int destroy);
