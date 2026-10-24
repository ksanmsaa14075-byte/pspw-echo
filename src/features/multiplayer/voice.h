// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Proximity voice chat in a session (ReSkate Extension/Multiplayer/Voice). Config key `voice`.
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RS_VOICE_MAGIC 'V'

// From pose_sync_tick's receive loop: a datagram starting with RS_VOICE_MAGIC from a session slot.
void voice_receive(int slot, const uint8_t *data, size_t len);
// Client tick (game thread): starts the audio threads once, sets each voice's volume from its distance.
void voice_tick(void);
int voice_enabled(void);
void voice_set_enabled(int on); // this boot only
const char *voice_status(void);
int voice_peer_talking(int slot); // a voice was received in the last 300 ms

#ifdef __cplusplus
}
#endif
