// SPDX-License-Identifier: GPL-3.0-or-later
// 2D software drawing on the OpenOrbis sample Scene2D (framebuffer) with FreeType text.
#pragma once
#ifndef GRAPHICS_USES_FONT
#error "build with -DGRAPHICS_USES_FONT (see Makefile)"
#endif
#include <stdint.h>
#include <string>
#include <vector>
#include "graphics.h" // toolchain samples/_common

namespace gfx {
constexpr int W = 1920, H = 1080;
struct Font {
    FT_Face face;
    int size;
};
// Loads Montserrat SemiBold / ExtraBold and Permanent Marker from `font_dir` (the ReSkate launcher's fonts).
bool init(const char *font_dir);
Font &small_font();  // 22 px, SemiBold
Font &body_font();   // 30 px, SemiBold
Font &title_font();  // 48 px, ExtraBold
Font &tile_font();   // 30 px, ExtraBold: tile headers
Font &action_font(); // 52 px, ExtraBold: the PLAY tile
Font &brand_font();  // 96 px, Permanent Marker: the wordmark

// Decodes the background photo (JPEG/PNG) into two framebuffer-sized caches: lightly darkened (home) and darker
// (sub pages), with a little spare around them for the slow pan. false: begin() falls back to a flat colour.
bool load_background(const void *data, size_t len);
// Starts a frame: blits the (panned) background. `dim` picks the darker cache. Without a background: fills `fallback`.
void begin(Color fallback, bool dim = false);
void rect(int x, int y, int w, int h, Color c);
// Translucent rectangle over what is already on screen; alpha 0..255.
void fill(int x, int y, int w, int h, Color c, int alpha);
// 3 px outline just outside x,y,w,h.
void outline(int x, int y, int w, int h, Color c, int t = 3);
int text_width(Font &f, const std::string &s);
// Baseline at y. Truncated with "..." beyond max_w (0 = no limit). Anti-aliased over what is on screen (`bg` is unused,
// kept so older call sites compile).
void text(Font &f, int x, int y, const std::string &s, Color fg, Color bg, int max_w = 0);
void present();

// PlayStation button glyphs, drawn procedurally (text() cannot: the font is ASCII-only). Face buttons are a coloured
// disc with a white symbol (authentic X/O/triangle/square); the d-pad is a grey plus with the active axis lit white.
enum Btn { BTN_CROSS, BTN_CIRCLE, BTN_TRIANGLE, BTN_SQUARE, BTN_DPAD_V, BTN_DPAD_H };
// Draws a `size` x `size` button glyph at (x, y). Images are built once per (kind, size) and cached.
void button_icon(int x, int y, int size, int kind);

// Straight-alpha RGBA8 bitmap (icons).
struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
};
// Decodes a PNG (stb_image) and box-downscales it to fit in max_side x max_side (never upscales). false on failure.
bool decode_image(const void *data, size_t len, int max_side, Image &out);
// Draws `img` scaled to dw x dh (box filter; plain blend when 1:1), over what is on screen (`bg` is unused).
// `alpha` 0..255 fades the whole image.
void draw_image(const Image &img, int x, int y, int dw, int dh, Color bg, int alpha = 255);
// `s` in `f`, tinted `fg`, rotated by rot_deg (negative = counter-clockwise) with a soft drop shadow; for the wordmark.
Image text_image(Font &f, const std::string &s, Color fg, float rot_deg, int shadow_dx, int shadow_dy, int shadow_alpha);
} // namespace gfx
