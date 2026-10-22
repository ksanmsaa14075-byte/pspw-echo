// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

// Dear ImGui drawn by a software rasterizer into a small CPU image (no GPU, no official SDK). The overlay thread copies that image into
// the displayed buffer (overlay.c).
#define RS_UI_W 1080
#define RS_UI_H 720

#ifdef __cplusplus
extern "C" {
#endif

// Runs one ImGui frame and returns the opaque RGBA8 image (R in the lowest byte), RS_UI_W x RS_UI_H.
const uint32_t *rs_ui_frame(void);
// Counts the frames really redrawn: the image is unchanged while it stays the same.
uint32_t rs_ui_serial(void);

#ifdef __cplusplus
}
#endif
