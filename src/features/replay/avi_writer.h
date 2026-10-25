// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stddef.h>
#include <stdint.h>

// Minimal AVI (RIFF) writer for the replay export: one MJPEG video stream, no audio, an 'idx1' index when the frames
// fit the caller's array. The I/O is behind function pointers so the same code runs on the console (sceKernel*) and
// in the host tests (stdio). The layout mirrors what ffmpeg's AVI muxer writes (checked with tools/... on first use):
//
//   RIFF 'AVI ' LIST 'hdrl' ('avih' LIST 'strl' ('strh' 'strf')) LIST 'movi' ('00dc' ...) 'idx1'
//
// 'idx1' chunk offsets are relative to the 'movi' fourcc, as ffmpeg writes them (the first frame is at offset 4).

typedef struct {
    // Writes len bytes, returns len or a negative value on error.
    int (*write)(void *ctx, const void *buf, size_t len);
    // Seeks to an absolute file offset, returns 0 on success.
    int (*seek)(void *ctx, int64_t off);
    void *ctx;
} avi_io;

typedef struct {
    avi_io io;
    int64_t pos, riff_size_pos, movi_size_pos, movi_tag_pos, avih_pos, strh_pos;
    uint32_t width, height, fps;
    uint32_t frames, max_frames, max_frame_bytes;
    uint32_t *sizes; // caller's array: frame sizes, in write order (used to rebuild the index at close)
    int ok;
} avi_writer;

// Starts the file: writes the RIFF/hdrl header and the empty 'movi' list. `sizes` holds up to `max_frames` frame
// lengths; when the capture is longer the file is still written, just without an index.
int avi_open(avi_writer *w, avi_io io, int width, int height, int fps, uint32_t *sizes, uint32_t max_frames);

// Appends one JPEG frame. Its dimensions must match the ones given to avi_open.
int avi_add_frame(avi_writer *w, const void *jpeg, uint32_t len);

// Writes the index, then patches the RIFF and 'movi' sizes, the frame counts and the rate. `duration_ms` is the wall
// time the capture took (0 to keep the nominal rate): the frames are then played back at the speed they were taken.
int avi_close(avi_writer *w, int64_t duration_ms);
