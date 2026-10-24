// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Step S2 of notes/re/multiplayer_00_plan.md: capture the local skater's pose and send it on the relay, receive and decode the
// others' (counted and logged, nothing is applied to the game yet). Config key `mp_sync`.
#include <stdint.h>

// From the skater animation hook, after the original ran (game thread). Ignores every component but the local skater's.
void pose_sync_capture(uint64_t component);
// From the client tick (game thread): drains the received datagrams, logs the rate every 5 s.
void pose_sync_tick(void);
// Pose buffer of a skater component (395 bones of 48 bytes: scale, rotation xyzw, position), checked readable; 0 if not.
uint64_t pose_sync_buffer(uint64_t component);
