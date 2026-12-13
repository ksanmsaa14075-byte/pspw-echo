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
// Nametag labels (overlay.c): text[i] drawn in row i of an RS_UI_W x (RS_LABEL_ROWS * RS_LABEL_H) image, transparent where alpha is 0;
// width[i] its width in pixels (0: empty), *row_h the rows' height (RS_LABEL_H at 100 %). Same thread as rs_ui_frame.
// Labels and chat follow the player's text size (SETTINGS, overlay_text_size in menu.ini): 100, 125 or 150 %, rendered at that size.
#define RS_LABEL_ROWS 8
#define RS_LABEL_H 36
#define RS_LABEL_H_MAX (RS_LABEL_H * 3 / 2)
#define RS_LABEL_FONT 26.f
const uint32_t *rs_ui_labels(const char *const *text, int n, int *width, int *row_h);
float rs_ui_text_scale(void); // 1, 1.25 or 1.5

// Chat panel (features/online/chat.c), the overlay's bottom-right corner: row i drawn at the left of an RS_CHAT_W x (RS_CHAT_ROWS *
// RS_CHAT_H) image, on an opaque pill, transparent where nothing is drawn. text[i] is "name\tmessage" (the name in colour, in the bold
// font) or a line of the session's own (no tab, drawn in `colours[i]`). alpha[i] dims the line towards the pill as it fades: the overlay
// writes pixels without reading the screen, so a fade cannot be translucent. width[i] its width in pixels (0: empty).
#define RS_CHAT_ROWS 6
#define RS_CHAT_H 34
#define RS_CHAT_H_MAX (RS_CHAT_H * 3 / 2)
#define RS_CHAT_W 1024
#define RS_CHAT_FONT 20.f
const uint32_t *rs_ui_chat(const char *const *text, const uint32_t *colours, const uint8_t *alpha, int n, int *width, int *row_h);
// The merge toast (features/mods/live.h, "Merging <mod>..."): `text` in white on a filled rectangle of the menu's blue, at the left
// of an RS_CHAT_W x *h image (RS_CHAT_H_MAX lines at most). *w its width in pixels. Same thread as rs_ui_frame.
const uint32_t *rs_ui_toast(const char *text, int *w, int *h);
// The plugins' screen shapes (plugins_shapes, in 1080-line pixels) into `dst`, an RS_LAYER_W x RS_LAYER_H image transparent where
// nothing is drawn, cut to their bounds: its top left is (*x, *y) on the 1080-line screen and *w x *h of it is drawn. 0: nothing.
// A shape under half opaque is left out: the overlay writes pixels without reading the screen (a tint over it would come out solid).
#define RS_LAYER_W 512
#define RS_LAYER_H 768
struct RsShape;
int rs_ui_shapes(const struct RsShape *s, int n, uint32_t *dst, int *x, int *y, int *w, int *h);

// A page of the game's pause menu, Multiplayer (slot 0), Mod Options (1) or Mod Manager (2), drawn under the game's own title the way
// ReSkate's overlay draws it (hub_page.cpp): an RS_PAGE_W x RS_PAGE_H image that starts RS_PAGE_Y lines down a 1080-line screen,
// transparent where nothing is drawn. `step` moves the page's own tab (-1, +1). Same thread as rs_ui_frame.
#define RS_PAGE_W 1920
#define RS_PAGE_Y 270
#define RS_PAGE_H 740
// buttons / sticks (-1000..1000) drive the Multiplayer page's focus; `fresh`: the page was just shown (the focus goes to its first control).
const uint32_t *rs_ui_page(int slot, int step, int online, uint32_t buttons, int lx, int ly, int rx, int ry, int fresh);

#ifdef __cplusplus
}
#endif
