// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui.h"
#include "config.h"
#include "home.h"
#include "util.h"
#include <algorithm>
#include <cstring>
#include <math.h>
#include <orbis/Pad.h>
#include <vector>

namespace ui {

static int g_margin = 0;
static const char *kUiFile = DATA_DIR "/launcher_ui.txt";

int margin() { return g_margin; }

void load() {
    std::string t;
    if (util::read_file(kUiFile, t)) {
        int v = atoi(util::kv(t, "margin").c_str());
        g_margin = std::max(0, std::min(100, v));
    }
}

void set_margin(int px) {
    g_margin = std::max(0, std::min(100, px));
    util::mkdirs(DATA_DIR);
    util::write_file(kUiFile, "margin=" + std::to_string(g_margin) + "\n");
}

unsigned poll_pad(int pad) {
    static unsigned prev;
    static int held;
    OrbisPadData pd;
    unsigned now = 0;
    if (pad >= 0 && scePadReadState(pad, &pd) == 0) {
        now = pd.buttons;
        const int lo = 128 - 64, hi = 128 + 64; // stick dead zone
        if (pd.leftStick.x < lo) now |= ORBIS_PAD_BUTTON_LEFT;
        if (pd.leftStick.x > hi) now |= ORBIS_PAD_BUTTON_RIGHT;
        if (pd.leftStick.y < lo) now |= ORBIS_PAD_BUTTON_UP;
        if (pd.leftStick.y > hi) now |= ORBIS_PAD_BUTTON_DOWN;
    }
    unsigned pressed = now & ~prev;
    const unsigned dirs_mask = ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN | ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_RIGHT;
    unsigned dirs = now & dirs_mask;
    held = dirs && dirs == (prev & dirs_mask) ? held + 1 : 0;
    if (held > 20 && held % 4 == 0)
        pressed |= dirs;
    prev = now;
    return pressed;
}

int badge_height() { return gfx::caption_font().size + S(8); }
int badge_width(const std::string &label) { return gfx::text_width(gfx::caption_font(), label) + S(18); }
void badge(int x, int y, const std::string &label, Color fill, Color ink, int fill_alpha) {
    const int h = badge_height();
    gfx::round_rect(x, y, badge_width(label), h, h / 2, fill, fill_alpha);
    gfx::text_top(gfx::caption_font(), x + S(9), y + S(4) - 2, label, ink);
}

void focus_ring(int x, int y, int w, int h) { gfx::outline(x - 1, y - 1, w + 2, h + 2, TEXT, 3); }

void arrow(int x, int y, Color c) {
    const float t = S(2);
    gfx::line(x - S(16), y, x, y, t, c);
    gfx::line(x - S(6), y - S(6), x + 0.7f, y + 0.7f, t, c);
    gfx::line(x - S(6), y + S(6), x + 0.7f, y - 0.7f, t, c);
}

void status_icon(int cx, int cy, Icon icon) {
    const float r = S(9), t = 2.2f * 1.3f;
    const Color white = {245, 245, 245};
    switch (icon) {
    case ICON_CHECK:
        gfx::circle(cx, cy, r, GOOD);
        gfx::line(cx - r * 0.45f, cy, cx - r * 0.1f, cy + r * 0.38f, t, white);
        gfx::line(cx - r * 0.1f, cy + r * 0.38f, cx + r * 0.5f, cy - r * 0.38f, t, white);
        break;
    case ICON_BUSY: {
        static unsigned spin;
        const float a = (spin++ % 120) * 6.2831853f / 120.0f;
        gfx::ring(cx, cy, r - 1.3f, 2.6f, white);
        gfx::line(cx, cy, cx + cosf(a) * r * 0.6f, cy + sinf(a) * r * 0.6f, 2.6f, white);
        gfx::line(cx, cy, cx, cy - r * 0.5f, 2.6f, white);
        break;
    }
    case ICON_FAIL:
        gfx::circle(cx, cy, r, DANGER);
        gfx::line(cx - r * 0.4f, cy - r * 0.4f, cx + r * 0.4f, cy + r * 0.4f, t, white);
        gfx::line(cx - r * 0.4f, cy + r * 0.4f, cx + r * 0.4f, cy - r * 0.4f, t, white);
        break;
    case ICON_WARNING:
        gfx::circle(cx, cy, r, WARN);
        gfx::line(cx, cy - r * 0.5f, cx, cy + r * 0.1f, 3.1f, INK);
        gfx::circle(cx, cy + r * 0.45f, 1.8f, INK);
        break;
    }
}

void draw_switch(int x, int y, bool on, bool focused) {
    const int r = SWITCH_H / 2;
    gfx::round_rect(x, y, SWITCH_W, SWITCH_H, r, on ? BLUE : Color{255, 255, 255}, on ? 255 : focused ? 51 : 33);
    gfx::circle(on ? x + SWITCH_W - r : x + r, y + SWITCH_H * 0.5f, r - S(3), on ? INK : Color{196, 202, 212});
    if (focused)
        focus_ring(x, y, SWITCH_W, SWITCH_H);
}

void tick_box(int x, int y, bool ticked, bool focused) {
    const int b = TICK, r = S(4);
    gfx::round_rect(x, y, b, b, r, ticked ? BLUE : Color{255, 255, 255}, ticked ? 255 : focused ? 41 : 23);
    if (!ticked)
        gfx::round_outline(x, y, b, b, r, {255, 255, 255}, focused ? 128 : 71, 1);
    else {
        gfx::line(x + b * 0.24f, y + b * 0.52f, x + b * 0.43f, y + b * 0.72f, S(2), INK);
        gfx::line(x + b * 0.43f, y + b * 0.72f, x + b * 0.78f, y + b * 0.30f, S(2), INK);
    }
    if (focused)
        focus_ring(x, y, b, b);
}

int segment_width(const std::string &label, const std::string &count) {
    return S(14) * 2 + gfx::text_width(gfx::small_font(), label) +
           (count.empty() ? 0 : S(7) + gfx::text_width(gfx::caption_font(), count));
}

int segment(int x, int y, int tall, const std::string &label, const std::string &count, bool chosen, bool focused, int place) {
    const int w = segment_width(label, count), corners = place == 0 ? 3 : place == 1 ? 1 : place == 3 ? 2 : 0;
    gfx::round_rect(x, y, w, tall, S(6), chosen ? BLUE : focused ? CARD_GREY : CARD, chosen ? 255 : CARD_A, corners);
    if (!chosen) // the outline's sides, shared by neighbours
        gfx::round_outline(x, y, w, tall, corners ? S(6) : 0, LINE, LINE_A, 1);
    gfx::Font &f = gfx::small_font();
    const int lx = x + S(14);
    gfx::text_top(f, lx, y + (tall - f.size) / 2 - 2, label, chosen ? INK : TEXT);
    if (!count.empty())
        gfx::text_top(gfx::caption_font(), lx + gfx::text_width(f, label) + S(7), y + (tall - gfx::caption_font().size) / 2 - 1,
                      count, chosen ? Color{0, 52, 102} : MUTED);
    if (focused)
        focus_ring(x, y, w, tall);
    return w;
}

static unsigned label_seed(const std::string &label) {
    unsigned seed = 7;
    for (char c : label)
        seed = seed * 31u + (unsigned)c;
    return seed;
}

void nav_tile(int x, int y, int w, const std::string &label, bool selected, bool focused, const std::string &count, bool accent) {
    const int h = NAV_H;
    gfx::rough_rect(x, y, w, h, selected ? BLUE : focused ? CARD_GREY : CARD, label_seed(label), selected ? 255 : CARD_A);
    gfx::Font &f = gfx::tile_font();
    gfx::text_top(f, x + S(16), y + (h - f.size) / 2 - 3, label, selected ? INK : TEXT);
    if (!count.empty()) {
        const int bh = badge_height();
        badge(x + w - S(14) - badge_width(count), y + (h - bh) / 2, count,
              selected ? INK : accent ? BLUE : Color{255, 255, 255}, !selected && accent ? INK : TEXT,
              selected ? 82 : accent ? 255 : 36);
    }
    if (focused)
        focus_ring(x, y, w, h);
}

void more_dots(int x, int y, int size, bool focused) {
    if (focused)
        gfx::round_rect(x, y, size, size, S(4), {255, 255, 255}, 26);
    for (int d = -1; d <= 1; d++)
        gfx::circle(x + size * 0.5f + d * S(6), y + size * 0.5f, 2.4f, focused ? TEXT : MUTED);
}

Page page(const std::string &title, int title_w) {
    Page p;
    const int m = g_margin;
    p.edge = S(28) + m;
    p.top = S(44) + m;
    p.right = gfx::W - p.edge;
    p.rail_x = p.edge + title_w;
    p.content_top = p.top + NAV_H + S(16);
    p.foot_y = gfx::H - 61 - S(10) - S(34) + 4; // the foot line sits on the hint bar
    gfx::rect(0, 0, gfx::W, gfx::H, PAGE);
    gfx::Font &f = gfx::marker_font();
    home::page_title(title, p.edge + S(2), p.top + (NAV_H - f.size) / 2 - 4, f);
    return p;
}

void page_foot(const Page &p, const std::string &right) {
    gfx::Font &f = gfx::small_font();
    gfx::text_top(f, p.right - gfx::text_width(f, right), p.foot_y + (S(34) - f.size) / 2, right, MUTED);
}

void tile(int x, int y, int w, int h, Color c) { gfx::fill(x, y, w, h, c, 235); }
void scrim(int alpha) { gfx::fill(0, 0, gfx::W, gfx::H, {4, 6, 9}, alpha); }

// ---- inline button glyphs (shared by hint_text / hint_width) ----
namespace {
struct Tok { const char *name; int kind; }; // kind >= 0: a gfx::Btn glyph; kind < 0: a labelled key-cap chip
const Tok kToks[] = {
    {"D-PAD", gfx::BTN_DPAD},        {"LEFT/RIGHT", gfx::BTN_DPAD_H}, {"UP/DOWN", gfx::BTN_DPAD_V}, {"TRIANGLE", gfx::BTN_TRIANGLE}, {"OPTIONS", -1},
    {"TOUCHPAD", -1},
    {"SQUARE", gfx::BTN_SQUARE},     {"CIRCLE", gfx::BTN_CIRCLE},  {"CROSS", gfx::BTN_CROSS},
    {"L1", -1},                      {"L2", -1},                   {"R1", -1},                    {"R2", -1},
    {"R3", -1},
    {"L3", -1},
};
inline char up(char c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
inline bool alnum(char c) { return (c >= '0' && c <= '9') || (up(c) >= 'A' && up(c) <= 'Z'); }
// Matches an UPPERCASE token at s[i], word-bounded; returns the entry or nullptr. Case-sensitive on purpose so prose
// words ("plugin options apply...") are not mistaken for buttons: hint strings spell the buttons in capitals.
const Tok *match(const std::string &s, size_t i) {
    for (const Tok &t : kToks) {
        size_t n = strlen(t.name);
        if (i + n > s.size())
            continue;
        bool eq = true;
        for (size_t k = 0; k < n; k++)
            if (s[i + k] != t.name[k]) { eq = false; break; }
        if (!eq)
            continue;
        if (i > 0 && alnum(s[i - 1]))
            continue;
        if (i + n < s.size() && alnum(s[i + n]))
            continue;
        return &t;
    }
    return nullptr;
}
// Key caps for the buttons without a symbol, in the face glyphs' colours (dark cap, light label) and sized to their
// band: L1/R1 rounded bumpers, L2/R2 pill triggers, L3/R3 pills ringed like a stick, OPTIONS / TOUCHPAD flat keys.
gfx::Font &chip_font(int s) { return gfx::key_font(std::max(11, (int)(s * 0.68f))); }
int chip_width(const std::string &label, int s) {
    return std::max(s, gfx::text_width(chip_font(s), label) + (int)(s * (label.size() <= 2 ? 0.6f : 0.8f)));
}
void chip(int x, int top, int s, const std::string &label) {
    const Color cap = {32, 32, 34}, ink = {200, 204, 212};
    const int w = chip_width(label, s);
    const bool trigger = label == "L2" || label == "R2", stick = label == "L3" || label == "R3";
    const int r = trigger || stick ? s / 2 : label.size() <= 2 ? s / 4 : s / 5;
    gfx::round_rect(x, top, w, s, r, cap);
    if (stick)
        gfx::round_outline(x + 2, top + 2, w - 4, s - 4, r - 2, ink, 150);
    else if (label.size() <= 2) // bumpers and triggers: the lit top edge of a shoulder button
        gfx::round_outline(x, top, w, s, r, {90, 94, 102}, 255);
    gfx::Font &f = chip_font(s);
    const int tw = gfx::text_width(f, label);
    gfx::text(f, x + (w - tw) / 2, top + (s + (int)(f.size * 0.72f)) / 2, label, ink, cap);
}
} // namespace

// Drawn width of a hint string (same layout as hint_text, nothing drawn): for sizing a button behind a label.
int hint_width(gfx::Font &f, const std::string &s) {
    int size = std::max(14, (int)(f.size * 0.9f)), gap = std::max(3, size / 6), w = 0;
    std::string run;
    for (size_t i = 0; i < s.size();) {
        const Tok *t = match(s, i);
        if (!t) { run += s[i++]; continue; }
        w += gfx::text_width(f, run);
        run.clear();
        w += (t->kind >= 0 ? size : chip_width(t->name, size)) + gap;
        i += strlen(t->name);
    }
    return w + gfx::text_width(f, run);
}

void page_header(const std::string &title) {
    gfx::fill(0, 0, gfx::W, 130, {6, 8, 12}, 150);
    gfx::rect(0, 129, gfx::W, 2, BLUE);
    home::page_title(title, 94 + g_margin, 22 + g_margin / 2, gfx::brand_font());
}

void scrollbar(int x, int y, int h, int first, int visible, int total) {
    if (total <= visible || total <= 0 || h <= 0)
        return;
    gfx::rect(x, y, 6, h, TILE);
    int th = std::max(30, h * visible / total);
    int ty = y + (h - th) * first / std::max(1, total - visible);
    gfx::rect(x, ty, 6, th, BLUE);
}

int wrapped_text(gfx::Font &f, int x, int y, int w, const std::string &s, Color fg, Color bg, int line_h, int max_lines) {
    std::vector<std::string> lines;
    std::string line, word;
    auto flush_word = [&]() {
        if (word.empty()) return;
        std::string t = line.empty() ? word : line + " " + word;
        if (!line.empty() && gfx::text_width(f, t) > w) {
            lines.push_back(line);
            line = word;
        } else
            line = t;
        word.clear();
    };
    for (char c : s) {
        if (c == ' ' ) flush_word();
        else if (c == '\n') { flush_word(); lines.push_back(line); line.clear(); }
        else word += c;
    }
    flush_word();
    if (!line.empty() || lines.empty()) lines.push_back(line);
    bool cut = max_lines > 0 && (int)lines.size() > max_lines;
    if (cut) lines.resize(max_lines);
    for (size_t i = 0; i < lines.size(); i++) {
        std::string l = lines[i];
        if (cut && i + 1 == lines.size()) l += "...";
        gfx::text(f, x, y + (int)i * line_h, l, fg, bg, w);
    }
    return (int)lines.size() * line_h;
}

void progress_bar(int x, int y, int w, int h, float frac) {
    gfx::rect(x, y, w, h, BG);
    if (frac >= 0) {
        gfx::rect(x, y, (int)(w * std::min(1.0f, frac)), h, BLUE);
        return;
    }
    static int spin;
    spin = (spin + 12) % w;
    gfx::rect(x + spin, y, std::min(w / 6, w - spin), h, BLUE);
}

// ---- modal ----
static struct {
    bool open = false;
    std::string title, msg, yes;
    std::function<void()> on_yes;
} M;

void confirm(const std::string &title, const std::string &msg, std::function<void()> on_yes, const char *yes_label) {
    M = {true, title, msg, yes_label, std::move(on_yes)};
}
bool modal_open() { return M.open; }

void draw_modal() {
    if (!M.open) return;
    scrim(190);
    const int w = 1000, h = 380, x = (gfx::W - w) / 2, y = (gfx::H - h) / 2;
    gfx::fill(x - 2, y - 2, w + 4, h + 4, TILE_LIGHT, 240);
    gfx::fill(x, y, w, h, PANEL, 245);
    gfx::text(gfx::title_font(), x + 40, y + 80, M.title, TEXT, PANEL, w - 80);
    wrapped_text(gfx::body_font(), x + 40, y + 140, w - 80, M.msg, MUTED, PANEL, 38, 4);
    int bw = hint_width(gfx::body_font(), M.yes) + 60;
    gfx::rect(x + 40, y + h - 90, bw, 56, BLUE);
    hint_text(gfx::body_font(), x + 70, y + h - 52, M.yes, INK, BLUE);
    hint_text(gfx::body_font(), x + 40 + bw + 40, y + h - 52, "CIRCLE: cancel", MUTED, PANEL);
}

bool modal_button(unsigned b) {
    if (!M.open) return false;
    if (b & ORBIS_PAD_BUTTON_CIRCLE) M.open = false;
    else if (b & ORBIS_PAD_BUTTON_CROSS) {
        auto fn = std::move(M.on_yes);
        M.open = false;
        if (fn) fn();
    }
    return true;
}

int tab_pill(int x, int y, int h, const std::string &label, bool selected) {
    int w = gfx::text_width(gfx::body_font(), label) + 56;
    Color bg = selected ? BLUE : TILE;
    gfx::rect(x, y, w, h, bg);
    gfx::text(gfx::body_font(), x + 28, y + h / 2 + 10, label, selected ? INK : MUTED, bg);
    return w;
}

int hint_text(gfx::Font &f, int x, int y, const std::string &s, Color fg, Color bg, int max_w) {
    const int size = std::max(14, (int)(f.size * 0.9f));      // glyph side
    const int top = y - (int)(f.size * 0.33f) - size / 2;     // centre the glyph on the text's x-height band
    const int gap = std::max(3, size / 6);
    int pen = x;
    std::string run;
    auto flush = [&]() {
        if (run.empty()) return;
        gfx::text(f, pen, y, run, fg, bg);
        pen += gfx::text_width(f, run);
        run.clear();
    };
    for (size_t i = 0; i < s.size();) {
        const Tok *t = match(s, i);
        if (!t) { run += s[i++]; continue; }
        flush();
        if (max_w > 0 && pen - x > max_w) break;
        if (t->kind >= 0) {
            gfx::button_icon(pen, top, size, t->kind);
            pen += size + gap;
        } else {
            std::string label(t->name);
            chip(pen, top, size, label);
            pen += chip_width(label, size) + gap;
        }
        i += strlen(t->name);
    }
    flush();
    return pen - x;
}

void button(int x, int y, int w, int h, const std::string &label, ButtonStyle style, bool focused) {
    if (style == PRIMARY) {
        gfx::round_rect(x, y, w, h, S(4), BLUE);
    } else {
        gfx::round_rect(x, y, w, h, S(4), CARD_GREY, 90);
        gfx::round_outline(x, y, w, h, S(4), style == DANGER_OUTLINE ? DANGER : LINE, style == DANGER_OUTLINE ? 200 : 62);
    }
    gfx::Font &f = gfx::small_font();
    const int tw = std::min(hint_width(f, label), w - S(12));
    hint_text(f, x + (w - tw) / 2, y + h / 2 + (int)(f.size * 0.36f), label,
              style == PRIMARY ? INK : style == DANGER_OUTLINE ? DANGER : TEXT, INK, w - S(12));
    if (focused)
        focus_ring(x, y, w, h);
}

void hint_bar(const std::string &hint) {
    int m = std::max(g_margin, 0);
    gfx::fill(0, gfx::H - 61 - m, gfx::W, 61 + m, {6, 8, 12}, 150);
    hint_text(gfx::small_font(), 79 + m, gfx::H - 14 - m, hint, {200, 204, 211}, PANEL, gfx::W - 160 - 2 * m);
}

} // namespace ui
