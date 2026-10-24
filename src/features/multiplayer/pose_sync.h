// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Step S2 of notes/re/multiplayer_00_plan.md: capture the local skater's pose and send it on the relay, receive and decode the
// others' (counted and logged). Config key `mp_sync`. Steps S3/S4: one skater entity per present peer, driven by its poses
// (notes/re/multiplayer_remote_spawn.md). Config key `mp_remote`.
#include <stdint.h>

// From the skater animation hook, after the original ran (game thread). Ignores every component but the local skater's.
void pose_sync_capture(uint64_t component);
// From the client tick (game thread): drains the received datagrams, logs the rate every 5 s.
void pose_sync_tick(void);
// Pose buffer of a skater component (395 bones of 48 bytes: scale, rotation xyzw, position), checked readable; 0 if not.
uint64_t pose_sync_buffer(uint64_t component);
// Same decode from an animation holder (the skater component's +0xa8, a board entity's ADDR_MP_BOARD_HOLDER): rig [holder+0x78].
uint64_t pose_sync_holder_buffer(uint64_t holder, unsigned bones);
// From the animation hook, after pose_sync_capture: writes the received pose into a remote skater's component (others: no-op).
void pose_sync_apply(uint64_t component);
// From the entity_create_core probe hook: the game created a skater entity (remembered, a remote one is made the same way).
void pose_sync_note_creation(uint64_t entity, uint64_t desc, const uint64_t *params);
// Menu (PLAYERS card): what a session slot shows; "" for a slot that is neither us nor a present peer.
const char *pose_sync_slot_status(int slot);
// For remote_cosmetics.c (game thread): the local skater entity, slot's remote skater entity, an entity's customization
// component (type range ADDR_MP_CUSTOMIZATION_TYPE_RANGE); 0 when none.
uint64_t pose_sync_local_entity(void);
uint64_t pose_sync_remote_entity(int slot);
uint64_t pose_sync_customization(uint64_t entity);
// For remote_board.c (client tick): requests the default appearance of `entity` (customization class of `local`'s), returns its
// customization component or 0; destroys an entity of `vtable` still alive in `context`, returns what was done (for the log).
uint64_t pose_sync_request_appearance(uint64_t entity, uint64_t local);
const char *pose_sync_destroy_entity(uint64_t entity, uint64_t vtable, uint64_t context);
// Game thread: world position of a present peer's last received root (no smoothing); 0 if none.
int pose_sync_peer_position(int slot, float pos[3]);
// Game thread: a present peer's last received root matrix / the local skater's world matrix (rows right, up, back, position); 0 if none.
int pose_sync_peer_root(int slot, float m[16]);
int pose_sync_local_root(float m[16]);
// The local skater's physics core (skater component +0x78), 0 if none. Not checked: callers check its vtable.
uint64_t pose_sync_local_core(void);
