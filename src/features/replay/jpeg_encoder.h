// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stddef.h>
#include <stdint.h>

// Baseline JPEG (JFIF, 4:2:0) encoder, self-contained: the replay export writes MJPEG frames with it (PS4 has no
// usable video encoder, see notes/re/replay_video_export.md). The transform and the tables follow the Go standard
// library's image/jpeg encoder (BSD-3-Clause, tools/go-dl/go/src/image/jpeg), rewritten in C without allocation.
//
// Source is BGRA8 (B in the lowest byte), `stride` bytes per row, `width` x `height` pixels. Returns the number of
// bytes written to `out`, or 0 when the output buffer is too small (nothing partial is guaranteed then).
size_t jpeg_encode_bgra(uint8_t *out, size_t cap, const uint8_t *bgra, int width, int height, int stride, int quality);
