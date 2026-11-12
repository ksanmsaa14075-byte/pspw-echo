// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui.h"
#include "config.h"
#include "home.h"
#include "util.h"
#include <algorithm>
#include <cstring>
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

void tile(int x, int y, int w, int h, Color c) { gfx::fill(x, y, w, h, c, 235); }
void scrim(int alpha) { gfx::fill(0, 0, gfx::W, gfx::H, {4, 6, 9}, alpha); }

// ---- inline button glyphs (shared by hint_text / hint_width) ----
namespace {
struct Tok { const char *name; int kind; }; // kind >= 0: a gfx::Btn glyph; kind < 0: a labelled key-cap chip
const Tok kToks[] = {
    {"LEFT/RIGHT", gfx::BTN_DPAD_H}, {"UP/DOWN", gfx::BTN_DPAD_V}, {"TRIANGLE", gfx::BTN_TRIANGLE}, {"OPTIONS", -1},
    {"SQUARE", gfx::BTN_SQUARE},     {"CIRCLE", gfx::BTN_CIRCLE},  {"CROSS", gfx::BTN_CROSS},
    {"L1", -1},                      {"L2", -1},                   {"R1", -1},                    {"R2", -1},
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
int chip_width(const std::string &label) { return gfx::text_width(gfx::small_font(), label) + 20; }
// A grey key-cap chip (L2, R1, OPTIONS...) with its label, in the icon band [top, top+s).
void chip(int x, int top, int s, const std::string &label) {
    gfx::fill(x, top, chip_width(label), s, {58, 62, 70}, 245);
    gfx::fill(x, top, chip_width(label), 2, {94, 100, 110}, 200);
    gfx::text(gfx::small_font(), x + 10, top + (s + 15) / 2 + 2, label, TEXT, {58, 62, 70});
}
// Drawn width of a hint string (same layout as hint_text, nothing drawn): for sizing a button behind a label.
int hint_width(gfx::Font &f, const std::string &s) {
    int size = std::max(14, (int)(f.size * 0.9f)), gap = std::max(3, size / 6), w = 0;
    std::string run;
    for (size_t i = 0; i < s.size();) {
        const Tok *t = match(s, i);
        if (!t) { run += s[i++]; continue; }
        w += gfx::text_width(f, run);
        run.clear();
        w += (t->kind >= 0 ? size : chip_width(t->name)) + gap;
        i += strlen(t->name);
    }
    return w + gfx::text_width(f, run);
}
} // namespace

void page_header(const std::string &title) {
    gfx::fill(0, 0, gfx::W, 130, {6, 8, 12}, 150);
    gfx::rect(0, 129, gfx::W, 2, BLUE);
    home::page_title(title, 70 + g_margin, 8 + g_margin / 2);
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
            pen += chip_width(label) + gap;
        }
        i += strlen(t->name);
    }
    flush();
    return pen - x;
}

void hint_bar(const std::string &hint) {
    int m = std::max(g_margin, 0);
    gfx::fill(0, gfx::H - 61 - m, gfx::W, 61 + m, {6, 8, 12}, 150);
    hint_text(gfx::small_font(), 79 + m, gfx::H - 14 - m, hint, {200, 204, 211}, PANEL, gfx::W - 160 - 2 * m);
}

} // namespace ui
