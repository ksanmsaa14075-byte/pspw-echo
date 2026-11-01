// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Replay keyframe smoothing (ReSkate Extension/ReplayKeyframes, notes/re/replay_keyframes.md). Config key `key_smooth`
 * (default 0) installs the hooks at boot and switches the smoothing; `key_smooth_amount` (menu value, 0..1, default 1) is
 * ReSkate's smoothness σ. Applies to the free camera's keys at the game's next rebuild of them (a key edit). */
void hook_key_smooth(void);
int rs_key_smooth_hooked(void);
/* Segments smoothed / left as the game built them / not matching their keys, since boot. */
void rs_key_smooth_counts(unsigned *smoothed, unsigned *stock, unsigned *mismatch);

#ifdef __cplusplus
}
#endif
