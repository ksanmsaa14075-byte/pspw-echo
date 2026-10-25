// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

// Replay video export: the PS4 has no usable video encoder (libSceVideoRecording / the game's MovieEncoder refuse to
// produce a file), so the plugin records the screen itself: the overlay's flip thread grabs the just-displayed buffer,
// an encoder thread turns each frame into a baseline JPEG and appends it to a Motion JPEG AVI under
// /data/OrbiSkate/replays. No audio, 960x540 (half of the 1080p display), 30 fps nominal; the AVI's rate is patched at
// stop from the wall time actually measured, so a slow capture still plays at real speed.
//
// Start and stop from the debug menu (SETTINGS > SCREEN); frames are dropped, never queued, when the encoder falls
// behind, so a slow console loses frames instead of slowing the game down.

// 1 while a capture is running.
int video_export_active(void);

// Starts a capture, or stops the one running. Returns 1 when a capture is now running.
int video_export_toggle(void);

// Called by the overlay's flip thread right after a flip, with the buffer being displayed: grabs it when recording.
void video_export_on_flip(const void *buf);

typedef struct {
    int active;
    uint32_t frames;      // frames written (this capture, or the last one)
    uint32_t dropped;     // flips skipped: both frame slots were still busy with the encoder
    uint32_t errors;      // frames the JPEG encoder or the AVI writer refused
    uint32_t grab_failed; // grabs the overlay refused (layout or pixel format not usable)
    double fps;           // frames written per second of wall time (0 while stopped)
    double grab_ms;       // mean time spent in the grab on the flip thread
    double encode_ms;     // mean time spent encoding a frame on the encoder thread
    double mb;            // size of the file
    char path[96];
} RsVideoExportStatus;

void video_export_status(RsVideoExportStatus *out);
