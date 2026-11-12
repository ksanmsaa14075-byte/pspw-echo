// SPDX-License-Identifier: GPL-3.0-or-later
#include "settings.h"
#include "applog.h"
#include "config.h"
#include "gfx.h"
#include "info.h"
#include "news.h"
#include "theme.h"
#include "ui.h"
#include "util.h"
#include <algorithm>
#include <vector>

#define PLUGIN_CONFIG DATA_DIR "/config.ini"
#define PLUGIN_MENU DATA_DIR "/menu.ini"

namespace settings {
namespace {
using namespace theme;

// Plugin switches (names and defaults from src/core/config.c RS_CONFIG; defaults must match it).
struct Sw { const char *key, *label; bool def; };
const Sw kSw[] = {
    {"update_check", "Plugin: check for updates at start", true},
    {"auto_update", "Plugin: download updates automatically", true},
    {"crash_log", "Plugin: crash log", true},
    {"discord", "Discord status (once linked)", true},
    {"chat", "Chat overlay", true},
    {"nametags", "Nametags over remote skaters", true},
    {"voice", "Voice chat", true},
    {"music", "Local music player", false},
    {"park_randomize", "Rotating parks (San Vansterdam)", true},
    {"atmosphere", "Atmosphere / time of day hooks", true},
    {"speed_hud", "Speed HUD", false},
    {"speed_hud_imperial", "Speed HUD in mph / ft", false},
    {"perf_hud", "Performance HUD", false},
};
constexpr int NSW = sizeof kSw / sizeof kSw[0];
// Row layout: 0 TLS, 1 start map, 2..2+NSW-1 switches, then Changelog, Legal, Account, Refresh news, About.
constexpr int R_TLS = 0, R_MAP = 1, R_SW = 2, R_CHANGELOG = R_SW + NSW, R_LEGAL = R_CHANGELOG + 1,
              R_ACCOUNT = R_LEGAL + 1, R_NEWS = R_ACCOUNT + 1, R_ABOUT = R_NEWS + 1, R_COUNT = R_ABOUT + 1;

std::string g_cfg, g_menu; // file contents, "" when absent

// Value of `key` in an ini text ("" absent).
std::string ini_get(const std::string &t, const char *key) { return util::kv(t, key); }

// Text with `key` set to `value` (replacing the line or appending), or removed when value is null.
std::string ini_set(const std::string &t, const char *key, const char *value) {
    std::string out, k = std::string(key) + "=";
    size_t pos = 0;
    bool done = false;
    while (pos < t.size()) {
        size_t e = t.find('\n', pos);
        if (e == std::string::npos) e = t.size();
        std::string ln = t.substr(pos, e - pos);
        if (ln.compare(0, k.size(), k) == 0) {
            if (value && !done) out += k + value + "\n";
            done = true;
        } else
            out += ln + "\n";
        pos = e + 1;
    }
    if (value && !done) out += k + value + "\n";
    return out;
}

// What the plugin will use: menu.ini wins over config.ini wins over the built-in default.
bool sw_on(const Sw &s) {
    std::string v = ini_get(g_menu, s.key);
    if (v.empty()) v = ini_get(g_cfg, s.key);
    return v.empty() ? s.def : v == "1";
}

void write_plugin_files(const char *key, const char *cfg_value) {
    util::mkdirs(DATA_DIR);
    g_cfg = ini_set(g_cfg, key, cfg_value);
    if (!util::write_file(PLUGIN_CONFIG, g_cfg))
        applog::line("cannot write " PLUGIN_CONFIG);
    if (!ini_get(g_menu, key).empty()) { // in-game menu value would override: drop it
        g_menu = ini_set(g_menu, key, nullptr);
        util::write_file(PLUGIN_MENU, g_menu);
    }
}

std::string map_value() {
    std::string v = ini_get(g_cfg, "lm_level");
    return v.empty() ? "bam" : v;
}
std::string map_label() {
    std::string v = map_value();
    return v == "bam" ? "San Vansterdam (default)" : v == "none" ? "Root only (empty level)" : v;
}
} // namespace

void load() {
    g_cfg.clear();
    g_menu.clear();
    util::read_file(PLUGIN_CONFIG, g_cfg);
    util::read_file(PLUGIN_MENU, g_menu);
}

int count() { return R_COUNT; }

std::string hint() { return "CROSS: change / open   CIRCLE: back   (plugin options apply at the next game start)"; }

namespace {
// A row is a toggle (ON/OFF pill) when it is the TLS option or one of the plugin switches; the rest open a page or
// cycle a value and show their detail as muted text with a chevron.
bool is_toggle(int row) { return row == R_TLS || (row >= R_SW && row < R_SW + NSW); }
// The section header shown before `row`, or nullptr. Sections follow the fixed row order (activate() maps by index).
const char *section_before(int row) {
    switch (row) {
    case R_TLS: return "LAUNCHER";
    case R_MAP: return "PLUGIN";
    case R_SW + 3: return "ONLINE & SOCIAL"; // discord
    case R_SW + 7: return "IN-GAME";         // music
    case R_SW + 10: return "HUD";            // speed_hud
    case R_CHANGELOG: return "ABOUT & LEGAL";
    default: return nullptr;
    }
}
// A compact state chip, right-aligned so its right edge is at `rx`. Returns its left edge.
int state_chip(int rx, int cy, const std::string &txt, Color fg, Color bg) {
    int tw = gfx::text_width(gfx::small_font(), txt), w = tw + 28, x = rx - w, y = cy - 17;
    gfx::fill(x, y, w, 34, bg, 255);
    gfx::text(gfx::small_font(), x + 14, cy + 8, txt, fg, bg);
    return x;
}
} // namespace

void draw(int &sel, int x, int y, int w, bool verify_tls) {
    struct Row { std::string l, r; Color c; };
    std::vector<Row> rows(R_COUNT);
    rows[R_TLS] = {"Verify TLS certificates", verify_tls ? "ON" : "OFF", verify_tls ? OK : WARN};
    rows[R_MAP] = {"Start map", map_label(), ACCENT};
    for (int i = 0; i < NSW; i++)
        rows[R_SW + i] = {kSw[i].label, sw_on(kSw[i]) ? "ON" : "OFF", sw_on(kSw[i]) ? OK : DIM};
    rows[R_CHANGELOG] = {"Changelog", "plugin release notes", DIM};
    rows[R_LEGAL] = {"Legal", "license, disclaimer, privacy", DIM};
    rows[R_ACCOUNT] = {"Account", "online sign-in", DIM};
    rows[R_NEWS] = {"Refresh news", "re-read the update channel", DIM};
    rows[R_ABOUT] = {"About", "launcher " LAUNCHER_VERSION, DIM};
    sel = std::max(0, std::min(sel, R_COUNT - 1));

    // ---- layout: section headers interleaved with the fixed row order ----
    struct Item { bool header; const char *sec; int row; };
    std::vector<Item> items;
    for (int i = 0; i < R_COUNT; i++) {
        if (const char *s = section_before(i))
            items.push_back({true, s, -1});
        items.push_back({false, nullptr, i});
    }
    const int rH = 50, hH = 58, padX = 36, padY = 28;
    const int cardH = 760, cw = w - 2 * padX;
    const int viewTop = y + padY, viewH = cardH - 2 * padY;

    // ---- the settings card ----
    ui::tile(x, y, w, cardH, PANEL);
    gfx::rect(x, y, 5, cardH, ACCENT);

    // Cumulative y of each item, and the selected row's position, to centre it in the viewport.
    std::vector<int> iy(items.size());
    int cur = 0, selTop = 0;
    for (size_t k = 0; k < items.size(); k++) {
        iy[k] = cur;
        if (!items[k].header && items[k].row == sel) selTop = cur;
        cur += items[k].header ? hH : rH;
    }
    int scroll = std::max(0, std::min(selTop - viewH / 2 + rH / 2, std::max(0, cur - viewH)));

    const int cx = x + padX;
    for (size_t k = 0; k < items.size(); k++) {
        int sy = viewTop + iy[k] - scroll;
        int ih = items[k].header ? hH : rH;
        if (sy + ih <= viewTop || sy >= viewTop + viewH)
            continue; // off the card
        if (items[k].header) {
            gfx::text(gfx::small_font(), cx, sy + 40, items[k].sec, ui::MUTED, PANEL);
            int tw = gfx::text_width(gfx::small_font(), items[k].sec);
            gfx::fill(cx + tw + 20, sy + 30, cw - tw - 20, 2, ui::MUTED, 90); // divider trailing the caption
            continue;
        }
        const Row &r = rows[items[k].row];
        bool s = items[k].row == sel;
        if (s) {
            gfx::fill(cx - 14, sy + 2, cw + 28, rH - 4, ui::TILE_LIGHT, 235);
            gfx::rect(cx - 14, sy + 2, 4, rH - 4, ACCENT);
        }
        int cy = sy + rH / 2;
        int rx = cx + cw; // right edge for the value / chip
        if (is_toggle(items[k].row)) {
            bool on = r.r == "ON";
            Color pbg = on ? OK : (items[k].row == R_TLS ? Color{74, 46, 20} : Color{48, 52, 60});
            Color pfg = on ? ui::INK : (items[k].row == R_TLS ? WARN : ui::MUTED);
            rx = state_chip(rx, cy, r.r, pfg, pbg) - 16;
        } else {
            gfx::text(gfx::body_font(), rx - 26, cy + 10, ">", s ? ACCENT : ui::MUTED, PANEL);
            int vw = gfx::text_width(gfx::small_font(), r.r);
            gfx::text(gfx::small_font(), rx - 48 - vw, cy + 8, r.r, r.c, PANEL, cw / 2);
            rx = rx - 48 - vw - 16;
        }
        gfx::text(gfx::body_font(), cx + 12, cy + 11, r.l, s ? TEXT : Color{206, 211, 220}, PANEL, rx - cx - 12);
    }

    // scroll indicator on the card's right edge
    ui::scrollbar(x + w - 14, viewTop, viewH, scroll, viewH, cur);
}

void activate(int sel, bool &verify_tls) {
    if (sel == R_TLS) {
        verify_tls = !verify_tls; // main.cpp persists it through its own save_settings()
    } else if (sel == R_MAP) {
        // Cycle bam <-> none. Free asset paths need the on-screen keyboard.
        // TODO(ime): when ime::prompt exists, let the user type a level asset path here.
        std::string v = map_value() == "bam" ? "none" : "bam";
        write_plugin_files("lm_level", v == "bam" ? nullptr : v.c_str());
        applog::line("lm_level=%s", v.c_str());
    } else if (sel >= R_SW && sel < R_SW + NSW) {
        const Sw &s = kSw[sel - R_SW];
        write_plugin_files(s.key, sw_on(s) ? "0" : "1");
        applog::line("%s=%d", s.key, sw_on(s));
    } else if (sel == R_CHANGELOG) info::open(info::CHANGELOG);
    else if (sel == R_LEGAL) info::open(info::LEGAL);
    else if (sel == R_ACCOUNT) info::open(info::ACCOUNT);
    else if (sel == R_NEWS) news::refresh();
    else if (sel == R_ABOUT) info::open(info::ABOUT);
}
} // namespace settings
