// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
// The toolchain's Scene2D keeps its framebuffer private and exposes only per-pixel writes; the launcher needs row
// blits and read-back for translucency, so it reads the members directly (layout is unaffected by access specifiers).
#define class struct
#include "graphics.h"
#undef class
#include "gfx.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_THREAD_LOCALS
#define STBI_NO_BMP
#define STBI_NO_PSD
#define STBI_NO_TGA
#define STBI_NO_GIF
#define STBI_NO_PIC
#define STBI_NO_PNM
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-parameter"
#include <stb/stb_image.h>
#pragma clang diagnostic pop

namespace gfx {

static Scene2D *g_scene;
static int g_frame;
static Font g_small, g_body, g_title, g_tile, g_action, g_brand;

static inline uint32_t *raw_fb() { return (uint32_t *)g_scene->frameBuffers[g_scene->activeFrameBufferIdx]; }
// All drawing (including alpha read-back) goes to ordinary cached memory; the video buffer is write-combined
// and reading it is very slow, so present() copies this back buffer into it once per frame.
static std::vector<uint32_t> g_back;
static inline uint32_t *fb() { return g_back.data(); }
static inline uint32_t enc(Color c) { return 0x80000000u | (c.r << 16) | (c.g << 8) | c.b; }
// p * (1 - a/256) + c * a/256 on packed XRGB; `a` 0..256, crb/cg are the colour premultiplied by a.
static inline uint32_t mix(uint32_t p, uint32_t crb, uint32_t cg, unsigned a) {
    unsigned ia = 256 - a;
    uint32_t rb = (((p & 0x00FF00FFu) * ia + crb) >> 8) & 0x00FF00FFu;
    uint32_t g = ((((p & 0x0000FF00u) * ia) >> 8) + cg) & 0x0000FF00u;
    return 0x80000000u | rb | g;
}
static inline void premul(Color c, unsigned a, uint32_t &crb, uint32_t &cg) {
    crb = ((uint32_t)c.r * a << 16) | ((uint32_t)c.b * a);
    cg = (uint32_t)c.g * a;
}

bool init(const char *font_dir) {
    g_scene = new Scene2D(W, H, 4);
    if (!g_scene->Init(0xC000000, 2))
        return false;
    g_back.assign((size_t)W * H, 0x80000000u);
    std::string d = font_dir;
    std::string semi = d + "/Montserrat-SemiBold.ttf", bold = d + "/Montserrat-ExtraBold.ttf", marker = d + "/PermanentMarker-Regular.ttf";
    g_small.size = 22;
    g_body.size = 30;
    g_title.size = 48;
    g_tile.size = 30;
    g_action.size = 52;
    g_brand.size = 96;
    // Missing font: keep going with the faces null (text() draws nothing) so the UI still shows and responds.
    bool ok = g_scene->InitFont(&g_small.face, semi.c_str(), g_small.size) &&
              g_scene->InitFont(&g_body.face, semi.c_str(), g_body.size) &&
              g_scene->InitFont(&g_title.face, bold.c_str(), g_title.size) &&
              g_scene->InitFont(&g_tile.face, bold.c_str(), g_tile.size) &&
              g_scene->InitFont(&g_action.face, bold.c_str(), g_action.size) &&
              g_scene->InitFont(&g_brand.face, marker.c_str(), g_brand.size);
    if (!ok)
        g_small.face = g_body.face = g_title.face = g_tile.face = g_action.face = g_brand.face = nullptr;
    return true;
}

Font &small_font() { return g_small; }
Font &body_font() { return g_body; }
Font &title_font() { return g_title; }
Font &tile_font() { return g_tile; }
Font &action_font() { return g_action; }
Font &brand_font() { return g_brand; }

// ---- background ----
constexpr int PAN_X = 32, PAN_Y = 18; // spare pixels on each side for the slow pan
constexpr int BG_W = W + 2 * PAN_X, BG_H = H + 2 * PAN_Y;
static std::vector<uint32_t> g_bg[2];

bool load_background(const void *data, size_t len) {
    Image im;
    if (!decode_image(data, len, BG_W, im) || im.w < BG_W || im.h < BG_H)
        return false;
    for (auto &v : g_bg)
        v.assign((size_t)BG_W * BG_H, 0);
    // The PC launcher's overlays (gui_home.cpp draw_photo): flat rgba(6,8,12,.38), a bottom fade to .92 from 45% height
    // and a top fade of .6 over the first 90 px at 720p. Same colour, so the three combine into one alpha.
    for (int y = 0; y < BG_H; y++) {
        float fy = (float)y / BG_H, keep = 1.0f - 0.38f;
        if (fy > 0.45f)
            keep *= 1.0f - 0.85f * (fy - 0.45f) / 0.55f; // 0.85 at the very bottom: the hint bar sits there
        float top = y / (BG_H * 0.125f);
        if (top < 1.0f)
            keep *= 1.0f - 0.6f * (1.0f - top);
        unsigned a = (unsigned)((1.0f - keep) * 256.0f), ad = (unsigned)(0.55f * 256.0f);
        uint32_t crb, cg, drb, dg;
        premul({6, 8, 12}, a, crb, cg);
        premul({4, 6, 9}, ad, drb, dg);
        for (int x = 0; x < BG_W; x++) {
            const uint8_t *p = &im.rgba[((size_t)y * im.w + x) * 4];
            uint32_t px = enc({p[0], p[1], p[2]});
            px = mix(px, crb, cg, a);
            g_bg[0][(size_t)y * BG_W + x] = px;
            g_bg[1][(size_t)y * BG_W + x] = mix(px, drb, dg, ad);
        }
    }
    return true;
}

void begin(Color fallback, bool dim) {
    if (g_bg[0].empty()) {
        std::fill(g_back.begin(), g_back.end(), enc(fallback));
        return;
    }
    int ox = PAN_X, oy = PAN_Y; // static: a 1 px/step pan reads as shaking
    const uint32_t *src = g_bg[dim ? 1 : 0].data() + (size_t)oy * BG_W + ox;
    uint32_t *dst = fb();
    for (int y = 0; y < H; y++)
        memcpy(dst + (size_t)y * W, src + (size_t)y * BG_W, W * sizeof(uint32_t));
}

static bool clip(int &x, int &y, int &w, int &h) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    return w > 0 && h > 0;
}

void rect(int x, int y, int w, int h, Color c) {
    if (!clip(x, y, w, h))
        return;
    uint32_t v = enc(c), *dst = fb();
    for (int j = 0; j < h; j++) {
        uint32_t *row = dst + (size_t)(y + j) * W + x;
        for (int i = 0; i < w; i++)
            row[i] = v;
    }
}

void fill(int x, int y, int w, int h, Color c, int alpha) {
    if (alpha >= 255) { rect(x, y, w, h, c); return; }
    if (alpha <= 0 || !clip(x, y, w, h))
        return;
    unsigned a = (unsigned)alpha + (alpha >> 7); // 0..256
    uint32_t crb, cg, *dst = fb();
    premul(c, a, crb, cg);
    for (int j = 0; j < h; j++) {
        uint32_t *row = dst + (size_t)(y + j) * W + x;
        for (int i = 0; i < w; i++)
            row[i] = mix(row[i], crb, cg, a);
    }
}

void outline(int x, int y, int w, int h, Color c, int t) {
    rect(x - t, y - t, w + 2 * t, t, c);
    rect(x - t, y + h, w + 2 * t, t, c);
    rect(x - t, y, t, h, c);
    rect(x + w, y, t, h, c);
}

// Printable ASCII only; any other byte is drawn as '?'.
static FT_UInt glyph(Font &f, unsigned char c) {
    if (c < 32 || c > 126)
        c = '?';
    return FT_Get_Char_Index(f.face, c);
}

// Rendered glyphs (printable ASCII) per face, so a frame never calls FreeType.
struct CachedGlyph {
    bool ok = false, loaded = false;
    int adv = 0, left = 0, top = 0, w = 0, h = 0;
    std::vector<uint8_t> px;
};
struct GlyphSet { CachedGlyph g[95]; };
static const CachedGlyph &cached(Font &f, unsigned char c) {
    static std::vector<std::pair<FT_Face, GlyphSet *>> sets;
    GlyphSet *gs = nullptr;
    for (auto &e : sets)
        if (e.first == f.face) { gs = e.second; break; }
    if (!gs) {
        gs = new GlyphSet;
        sets.push_back({f.face, gs});
    }
    if (c < 32 || c > 126)
        c = '?';
    CachedGlyph &cg = gs->g[c - 32];
    if (!cg.loaded) {
        cg.loaded = true;
        if (FT_Load_Glyph(f.face, FT_Get_Char_Index(f.face, c), FT_LOAD_RENDER) == 0) {
            FT_GlyphSlot sl = f.face->glyph;
            cg.ok = true;
            cg.adv = sl->advance.x >> 6;
            cg.left = sl->bitmap_left;
            cg.top = sl->bitmap_top;
            cg.w = (int)sl->bitmap.width;
            cg.h = (int)sl->bitmap.rows;
            cg.px.resize((size_t)cg.w * cg.h);
            for (int r = 0; r < cg.h; r++)
                memcpy(&cg.px[(size_t)r * cg.w], sl->bitmap.buffer + r * sl->bitmap.pitch, cg.w);
        }
    }
    return cg;
}

int text_width(Font &f, const std::string &s) {
    int w = 0;
    if (!f.face)
        return 0;
    for (unsigned char c : s)
        w += cached(f, c).adv;
    return w;
}

void text(Font &f, int x, int y, const std::string &str, Color fg, Color, int max_w) {
    if (!f.face)
        return;
    std::string s = str;
    if (max_w > 0 && text_width(f, s) > max_w) {
        int dots = text_width(f, "...");
        int w = text_width(f, s);
        while (!s.empty() && w + dots > max_w) {
            w -= cached(f, (unsigned char)s.back()).adv;
            s.pop_back();
        }
        s += "...";
    }
    uint32_t *dst = fb();
    int pen = x;
    for (unsigned char c : s) {
        const CachedGlyph &g = cached(f, c);
        if (!g.ok)
            continue;
        for (int row = 0; row < g.h; row++) {
            int py = y - g.top + row;
            if (py < 0 || py >= H)
                continue;
            for (int col = 0; col < g.w; col++) {
                unsigned a = g.px[(size_t)row * g.w + col];
                int px = pen + g.left + col;
                if (!a || px < 0 || px >= W)
                    continue;
                a += a >> 7;
                uint32_t crb, cg;
                premul(fg, a, crb, cg);
                uint32_t &d = dst[(size_t)py * W + px];
                d = mix(d, crb, cg, a);
            }
        }
        pen += g.adv;
    }
}

// ---- PlayStation button glyphs ----
// Authentic DualShock colours; the symbol is white on a coloured disc. The d-pad is monochrome.
static inline float seg_dist(float px, float py, float ax, float ay, float bx, float by) {
    float vx = bx - ax, vy = by - ay, wx = px - ax, wy = py - ay;
    float t = (vx * vx + vy * vy) > 0 ? (wx * vx + wy * vy) / (vx * vx + vy * vy) : 0;
    t = std::max(0.0f, std::min(1.0f, t));
    float dx = px - (ax + t * vx), dy = py - (ay + t * vy);
    return sqrtf(dx * dx + dy * dy);
}
// Rounded-rect signed distance (<=0 inside), centre (cx,cy), half extents (hx,hy), corner radius rr.
static inline float rrect_dist(float px, float py, float cx, float cy, float hx, float hy, float rr) {
    float qx = fabsf(px - cx) - (hx - rr), qy = fabsf(py - cy) - (hy - rr);
    float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
    return sqrtf(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - rr;
}

static Image make_button(int n, int kind) {
    Image im;
    im.w = im.h = n;
    im.rgba.assign((size_t)n * n * 4, 0);
    const float c = n * 0.5f;
    const Color white = {236, 239, 244};
    Color disc{};
    switch (kind) {
    case BTN_CROSS: disc = {46, 101, 214}; break;    // blue
    case BTN_CIRCLE: disc = {214, 64, 64}; break;    // red
    case BTN_TRIANGLE: disc = {52, 178, 150}; break; // teal / mint green
    case BTN_SQUARE: disc = {214, 96, 170}; break;   // pink
    default: break;
    }
    const bool dpad = kind == BTN_DPAD_V || kind == BTN_DPAD_H;
    const Color dim = {112, 118, 130};
    const float r = n * 0.45f, hw = n * 0.055f, ir = n * 0.24f; // disc radius, stroke half-width, symbol reach
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            float px = x + 0.5f, py = y + 0.5f;
            float alpha, symA = 0; // 0..1
            Color base;
            if (dpad) {
                float covV = std::max(0.0f, std::min(1.0f, 0.5f - rrect_dist(px, py, c, c, n * 0.17f, n * 0.46f, n * 0.07f)));
                float covH = std::max(0.0f, std::min(1.0f, 0.5f - rrect_dist(px, py, c, c, n * 0.46f, n * 0.17f, n * 0.07f)));
                alpha = std::max(covV, covH);
                float active = kind == BTN_DPAD_V ? covV : covH; // lit axis is white, the other stays grey
                base = {(uint8_t)(dim.r + (white.r - dim.r) * active), (uint8_t)(dim.g + (white.g - dim.g) * active),
                        (uint8_t)(dim.b + (white.b - dim.b) * active)};
            } else {
                float d = sqrtf((px - c) * (px - c) + (py - c) * (py - c));
                alpha = std::max(0.0f, std::min(1.0f, r - d + 0.5f));
                float sd = 1e9f;
                if (kind == BTN_CROSS) {
                    sd = std::min(seg_dist(px, py, c - ir, c - ir, c + ir, c + ir), seg_dist(px, py, c - ir, c + ir, c + ir, c - ir));
                } else if (kind == BTN_CIRCLE) {
                    sd = fabsf(d - ir);
                } else if (kind == BTN_SQUARE) {
                    float s = ir * 0.9f;
                    sd = std::min(std::min(seg_dist(px, py, c - s, c - s, c + s, c - s), seg_dist(px, py, c + s, c - s, c + s, c + s)),
                                  std::min(seg_dist(px, py, c + s, c + s, c - s, c + s), seg_dist(px, py, c - s, c + s, c - s, c - s)));
                } else if (kind == BTN_TRIANGLE) {
                    float ax = c, ay = c - ir, bx = c - ir * 0.9f, by = c + ir * 0.6f, dx2 = c + ir * 0.9f, dy2 = c + ir * 0.6f;
                    sd = std::min(std::min(seg_dist(px, py, ax, ay, bx, by), seg_dist(px, py, bx, by, dx2, dy2)), seg_dist(px, py, dx2, dy2, ax, ay));
                }
                symA = std::max(0.0f, std::min(1.0f, hw - sd + 0.5f)) * alpha;
                base = disc;
            }
            if (alpha <= 0)
                continue;
            uint8_t *o = &im.rgba[((size_t)y * n + x) * 4];
            o[0] = (uint8_t)(base.r + (white.r - base.r) * symA);
            o[1] = (uint8_t)(base.g + (white.g - base.g) * symA);
            o[2] = (uint8_t)(base.b + (white.b - base.b) * symA);
            o[3] = (uint8_t)(alpha * 255.0f);
        }
    return im;
}

void button_icon(int x, int y, int size, int kind) {
    if (size <= 0)
        return;
    static std::vector<std::pair<int, Image>> cache; // key = kind * 1000 + size
    int key = kind * 1000 + size;
    const Image *im = nullptr;
    for (auto &e : cache)
        if (e.first == key) { im = &e.second; break; }
    if (!im) {
        cache.push_back({key, make_button(size, kind)});
        im = &cache.back().second;
    }
    draw_image(*im, x, y, im->w, im->h, {0, 0, 0});
}

void draw_image(const Image &img, int x, int y, int dw, int dh, Color, int alpha) {
    if (img.w <= 0 || img.h <= 0 || dw <= 0 || dh <= 0 || alpha <= 0)
        return;
    uint32_t *dst = fb();
    unsigned fade = (unsigned)alpha + (alpha >> 7); // 0..256
    auto put = [&](int px, int py, unsigned r, unsigned g, unsigned b, unsigned a) { // a 0..255
        a = a * fade >> 8;
        if (!a) return;
        a += a >> 7;
        uint32_t &d = dst[(size_t)py * W + px];
        uint32_t crb = ((r * a) << 16) | (b * a);
        d = mix(d, crb, g * a, a);
    };
    if (dw == img.w && dh == img.h) { // 1:1, no resampling
        for (int j = 0; j < dh; j++) {
            int py = y + j;
            if (py < 0 || py >= H) continue;
            for (int i = 0; i < dw; i++) {
                int px = x + i;
                if (px < 0 || px >= W) continue;
                const uint8_t *p = &img.rgba[((size_t)j * img.w + i) * 4];
                put(px, py, p[0], p[1], p[2], p[3]);
            }
        }
        return;
    }
    for (int dy = 0; dy < dh; dy++) {
        int py = y + dy;
        if (py < 0 || py >= H)
            continue;
        int sy0 = dy * img.h / dh, sy1 = std::max(sy0 + 1, (dy + 1) * img.h / dh);
        for (int dx = 0; dx < dw; dx++) {
            int px = x + dx;
            if (px < 0 || px >= W)
                continue;
            int sx0 = dx * img.w / dw, sx1 = std::max(sx0 + 1, (dx + 1) * img.w / dw);
            unsigned r = 0, g = 0, b = 0, a = 0, n = 0;
            for (int sy = sy0; sy < sy1 && sy < img.h; sy++)
                for (int sx = sx0; sx < sx1 && sx < img.w; sx++) {
                    const uint8_t *p = &img.rgba[((size_t)sy * img.w + sx) * 4];
                    r += p[0] * p[3];
                    g += p[1] * p[3];
                    b += p[2] * p[3];
                    a += p[3];
                    n++;
                }
            if (!n || !a)
                continue;
            put(px, py, r / a, g / a, b / a, a / n);
        }
    }
}

Image text_image(Font &f, const std::string &s, Color fg, float rot_deg, int sdx, int sdy, int salpha) {
    Image out;
    if (!f.face || s.empty())
        return out;
    const int pad = 24, asc = (int)(f.face->size->metrics.ascender >> 6), desc = (int)(-(f.face->size->metrics.descender >> 6));
    const int mw = text_width(f, s) + 2 * pad, mh = asc + desc + 2 * pad;
    std::vector<uint8_t> mask((size_t)mw * mh, 0);
    int pen = pad;
    for (unsigned char c : s) {
        if (FT_Load_Glyph(f.face, glyph(f, c), FT_LOAD_RENDER) != 0)
            continue;
        FT_GlyphSlot g = f.face->glyph;
        for (int row = 0; row < (int)g->bitmap.rows; row++)
            for (int col = 0; col < (int)g->bitmap.width; col++) {
                int px = pen + g->bitmap_left + col, py = pad + asc - g->bitmap_top + row;
                if (px >= 0 && px < mw && py >= 0 && py < mh) {
                    uint8_t &m = mask[(size_t)py * mw + px];
                    m = std::max<int>(m, g->bitmap.buffer[row * g->bitmap.pitch + col]);
                }
            }
        pen += g->advance.x >> 6;
    }
    float rad = rot_deg * 3.14159265f / 180.0f, cs = cosf(rad), sn = sinf(rad);
    int ow = (int)(fabsf(mw * cs) + fabsf(mh * sn)) + 1, oh = (int)(fabsf(mw * sn) + fabsf(mh * cs)) + 1;
    out.w = ow;
    out.h = oh;
    out.rgba.assign((size_t)ow * oh * 4, 0);
    auto sample = [&](float sx, float sy) -> float { // bilinear mask coverage, 0..1
        if (sx < 0 || sy < 0 || sx >= mw - 1 || sy >= mh - 1) return 0;
        int ix = (int)sx, iy = (int)sy;
        float fx = sx - ix, fy = sy - iy;
        const uint8_t *m = &mask[(size_t)iy * mw + ix];
        float top = m[0] + (m[1] - m[0]) * fx, bot = m[mw] + (m[mw + 1] - m[mw]) * fx;
        return (top + (bot - top) * fy) / 255.0f;
    };
    for (int y = 0; y < oh; y++)
        for (int x = 0; x < ow; x++) {
            // Inverse rotation about the image centres, once for the glyphs and once shifted for the shadow.
            auto cover = [&](int ox, int oy) {
                float dx = x - ox - ow * 0.5f, dy = y - oy - oh * 0.5f;
                return sample(dx * cs + dy * sn + mw * 0.5f, -dx * sn + dy * cs + mh * 0.5f);
            };
            float af = cover(0, 0), as = cover(sdx, sdy) * salpha / 255.0f;
            float a = af + as * (1 - af);
            if (a <= 0.0f) continue;
            uint8_t *o = &out.rgba[((size_t)y * ow + x) * 4];
            float k = af / a; // shadow is black
            o[0] = (uint8_t)(fg.r * k);
            o[1] = (uint8_t)(fg.g * k);
            o[2] = (uint8_t)(fg.b * k);
            o[3] = (uint8_t)(a * 255.0f);
        }
    return out;
}

bool decode_image(const void *data, size_t len, int max_side, Image &out) {
    int w = 0, h = 0, comp = 0;
    stbi_uc *px = stbi_load_from_memory((const stbi_uc *)data, (int)len, &w, &h, &comp, 4);
    if (!px)
        return false;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) {
        stbi_image_free(px);
        return false;
    }
    int dw = w, dh = h;
    if (w > max_side || h > max_side) {
        if (w >= h) { dw = max_side; dh = std::max(1, h * max_side / w); }
        else { dh = max_side; dw = std::max(1, w * max_side / h); }
    }
    out.w = dw;
    out.h = dh;
    out.rgba.assign((size_t)dw * dh * 4, 0);
    for (int dy = 0; dy < dh; dy++) {
        int sy0 = dy * h / dh, sy1 = std::max(sy0 + 1, (dy + 1) * h / dh);
        for (int dx = 0; dx < dw; dx++) {
            int sx0 = dx * w / dw, sx1 = std::max(sx0 + 1, (dx + 1) * w / dw);
            unsigned r = 0, g = 0, b = 0, a = 0, n = 0;
            for (int sy = sy0; sy < sy1 && sy < h; sy++)
                for (int sx = sx0; sx < sx1 && sx < w; sx++) {
                    const stbi_uc *p = px + ((size_t)sy * w + sx) * 4;
                    r += p[0] * p[3];
                    g += p[1] * p[3];
                    b += p[2] * p[3];
                    a += p[3];
                    n++;
                }
            uint8_t *o = &out.rgba[((size_t)dy * dw + dx) * 4];
            if (a) {
                o[0] = r / a;
                o[1] = g / a;
                o[2] = b / a;
            }
            o[3] = n ? a / n : 0;
        }
    }
    stbi_image_free(px);
    return true;
}

void present() {
    memcpy(raw_fb(), g_back.data(), g_back.size() * sizeof(uint32_t));
    g_scene->SubmitFlip(g_frame);
    g_scene->FrameWait(g_frame);
    g_scene->FrameBufferSwap();
    g_frame++;
}

} // namespace gfx
