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

// Settings (VOICE tab). The VOICE_* ones are kept in menu.ini as voice_<name>; the self mute and the per-player ones last this boot
// (the player ones reset when the session ends: a slot is reused by whoever joins next).
enum { VOICE_OUT_VOL, VOICE_MIC_VOL, VOICE_PTT, VOICE_PROXIMITY, VOICE_DISTANCE, VOICE_SETTING_COUNT };
int voice_setting(int id);          // OUT_VOL, MIC_VOL: percent 0..200; PTT, PROXIMITY: 0 / 1; DISTANCE: metres 10..100
void voice_setting_set(int id, int value);
int voice_self_muted(void);
void voice_self_mute_set(int on);
int voice_peer_muted(int slot);
void voice_peer_mute_set(int slot, int on);
int voice_peer_volume(int slot);    // percent 0..200
void voice_peer_volume_set(int slot, int pct);

#ifdef __cplusplus
}
#endif
