// SPDX-License-Identifier: GPL-3.0-or-later
#include "settings.h"
#include "applog.h"
#include "config.h"
#include "gfx.h"
#include "info.h"
#include "news.h"
#include "ui.h"
#include "util.h"
#include <algorithm>
#include <orbis/Pad.h>
#include <vector>

#define PLUGIN_CONFIG DATA_DIR "/config.ini"
#define PLUGIN_MENU DATA_DIR "/menu.ini"

namespace settings {
namespace {

// Plugin switches (names and defaults from src/core/config.c RS_CONFIG; defaults must match it).
struct Sw { const char *key, *label, *note; bool def; };
const Sw kSw[] = {
    {"update_check", "Check for updates", "Reads the release channel when the game starts", true},
    {"auto_update", "Download updates", "Off: a new build is only announced", true},
    {"crash_log", "Crash log", "", true},
    {"discord", "Discord status", "The map and the session on your profile, once linked in ONLINE > STATUS", true},
    {"chat", "Chat", "Session log and messages bottom right; the touchpad opens the keyboard", true},
    {"nametags", "Nametags", "Names over the remote skaters", true},
    {"voice", "Voice chat", "", true},
    {"music", "Music player", "Your own music in ADDONS > MUSIC (untested on console)", false},
    {"park_randomize", "Rotating parks", "A random layout in each San Vansterdam lot once per boot", true},
    {"atmosphere", "Atmosphere", "Time of day and weather hooks", true},
    {"speed_hud", "Speed HUD", "Speed, air time and height top left, menu closed", false},
    {"speed_hud_imperial", "Speed HUD in mph and ft", "Instead of km/h and m", false},
    {"perf_hud", "Performance HUD", "Client update and frame timing top left, menu closed", false},
};

// A row: a plugin switch (kSw index), the TLS option, or an action.
enum Kind { K_SWITCH, K_TLS, K_ACTION };
enum Act { A_UPDATE, A_NEWS, A_CHANGELOG, A_LEGAL, A_ACCOUNT, A_ABOUT };
struct Row { Kind kind; int id; const char *label, *note; };
struct Group { const char *caption; std::vector<Row> rows; };
struct Tab { const char *name; bool plugin; std::vector<Group> groups; };

Row sw(int i) { return {K_SWITCH, i, kSw[i].label, kSw[i].note}; }
const std::vector<Tab> &tabs() {
    static const std::vector<Tab> t = {
        {"General", false,
         {{"NETWORK", {{K_TLS, 0, "Verify TLS certificates", "Turn it off only if downloads fail with a certificate error"}}},
          {"PLUGIN", {{K_ACTION, A_UPDATE, "Update the plugin now", "Downloads the release channel's build; the game uses it at its next start"},
                      {K_ACTION, A_NEWS, "Refresh news", "Reads the update channel again"}}}}},
        {"About", false,
         {{"ABOUT & LEGAL", {{K_ACTION, A_CHANGELOG, "Changelog", "Plugin release notes"},
                             {K_ACTION, A_LEGAL, "Legal", "License, disclaimer, privacy"},
                             {K_ACTION, A_ACCOUNT, "Account", "Online sign-in"},
                             {K_ACTION, A_ABOUT, "About", "Launcher " LAUNCHER_VERSION}}}}},
        {"General", true, {{"UPDATES", {sw(0), sw(1)}}, {"DIAGNOSTICS", {sw(2)}}}},
        {"Online", true, {{"ONLINE & SOCIAL", {sw(3), sw(4), sw(5), sw(6)}}}},
        {"In-game", true, {{"IN-GAME", {sw(7), sw(8), sw(9)}}, {"HUD", {sw(10), sw(11), sw(12)}}}},
    };
    return t;
}
int g_tab, g_row; // the open tab, the focused row in it (rows counted across its groups)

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

} // namespace

void load() {
    g_cfg.clear();
    g_menu.clear();
    util::read_file(PLUGIN_CONFIG, g_cfg);
    util::read_file(PLUGIN_MENU, g_menu);
    // lm_level is a plugin debug key (none = DingoLevel_Root alone, stuck on the loading screen). Older launchers
    // exposed it as "Start map": drop it so the plugin falls back to its built-in bam.
    if (!ini_get(g_cfg, "lm_level").empty()) {
        write_plugin_files("lm_level", nullptr);
        applog::line("lm_level removed from " PLUGIN_CONFIG);
    }
}

std::string hint() { return "L1/R1  Page      UP/DOWN  Move      CROSS  Change      CIRCLE  Back"; }

namespace {
int row_count(const Tab &t) {
    int n = 0;
    for (auto &g : t.groups) n += (int)g.rows.size();
    return n;
}
bool row_on(const Row &r, bool verify_tls) { return r.kind == K_TLS ? verify_tls : sw_on(kSw[r.id]); }
} // namespace

void draw(bool verify_tls, bool plugin_ok) {
    using ui::S;
    const ui::Page p = ui::page("SETTINGS", S(232));
    const Tab &open = tabs()[g_tab];
    ui::nav_tile(p.rail_x, p.top, S(196), "LAUNCHER", !open.plugin, false);
    ui::nav_tile(p.rail_x + S(196) + S(8), p.top, S(196), "PLUGIN", open.plugin, false);

    // the open side's tabs
    const int tall = S(30);
    int x = p.edge, first = -1, last = -1;
    for (int i = 0; i < (int)tabs().size(); i++)
        if (tabs()[i].plugin == open.plugin) {
            if (first < 0) first = i;
            last = i;
        }
    for (int i = first; i <= last; i++)
        x += ui::segment(x, p.content_top, tall, tabs()[i].name, "", i == g_tab, false,
                         first == last ? 0 : i == first ? 1 : i == last ? 3 : 2);

    // the rows, a box per group
    gfx::Font &f = gfx::small_font(), &cap = gfx::caption_font();
    const int w = p.right - p.edge, pad = S(16);
    int y = p.content_top + tall + S(10), index = 0;
    for (auto &g : open.groups) {
        y += S(2);
        gfx::text_top(cap, p.edge, y, g.caption, ui::MUTED);
        y += cap.size + S(5);
        int box_h = 0;
        for (auto &r : g.rows) box_h += *r.note ? S(58) : S(46);
        gfx::round_rect(p.edge, y, w, box_h, S(6), ui::CARD);
        gfx::round_outline(p.edge, y, w, box_h, S(6), ui::LINE, ui::LINE_A);
        int ry = y;
        for (size_t k = 0; k < g.rows.size(); k++, index++) {
            const Row &r = g.rows[k];
            const int rh = *r.note ? S(58) : S(46);
            const bool focused = index == g_row;
            if (k)
                gfx::fill(p.edge + 1, ry, w - 2, 1, ui::LINE, ui::LINE_A);
            if (focused)
                gfx::fill(p.edge + 1, ry + 1, w - 2, rh - 1, ui::LINE, 10);
            const int text_h = f.size + (*r.note ? S(3) + f.size : 0), ty = ry + (rh - text_h) / 2 - 2;
            const int control = r.kind == K_ACTION ? S(30) : ui::SWITCH_W;
            const int tw = w - pad * 3 - control;
            gfx::text_top(f, p.edge + pad, ty, r.label, ui::TEXT, tw);
            if (*r.note)
                gfx::text_top(f, p.edge + pad, ty + f.size + S(3), r.note, ui::MUTED, tw);
            if (r.kind == K_ACTION)
                ui::arrow(p.edge + w - pad, ry + rh / 2, focused ? ui::TEXT : ui::MUTED);
            else
                ui::draw_switch(p.edge + w - pad - ui::SWITCH_W, ry + (rh - ui::SWITCH_H) / 2, row_on(r, verify_tls), focused);
            if (focused)
                ui::focus_ring(p.edge + 2, ry + 2, w - 4, rh - 4);
            ry += rh;
        }
        y += box_h + S(6) + S(8);
    }
    if (open.plugin) {
        gfx::text_top(f, p.edge, y + S(4), "The plugin reads these when the game starts.", ui::MUTED);
    }

    news::Data d = news::get();
    ui::page_foot(p, std::string(plugin_ok ? "Plugin installed" : "Plugin not installed") +
                         (d.loaded ? "   /   latest " + d.version : ""));
}

Action on_button(unsigned b, bool &verify_tls) {
    const int n = (int)tabs().size();
    if (b & ORBIS_PAD_BUTTON_L1) g_tab = (g_tab + n - 1) % n, g_row = 0;
    if (b & ORBIS_PAD_BUTTON_R1) g_tab = (g_tab + 1) % n, g_row = 0;
    const Tab &t = tabs()[g_tab];
    const int rows = row_count(t);
    if (b & ORBIS_PAD_BUTTON_UP) g_row = (g_row + rows - 1) % rows;
    if (b & ORBIS_PAD_BUTTON_DOWN) g_row = (g_row + 1) % rows;
    if (!(b & ORBIS_PAD_BUTTON_CROSS))
        return NONE;
    const Row *r = nullptr;
    int i = g_row;
    for (auto &g : t.groups)
        for (auto &x : g.rows)
            if (!i--) r = &x;
    switch (r->kind) {
    case K_TLS: verify_tls = !verify_tls; break; // main.cpp persists it through its own save_settings()
    case K_SWITCH: {
        const Sw &s = kSw[r->id];
        write_plugin_files(s.key, sw_on(s) ? "0" : "1");
        applog::line("%s=%d", s.key, sw_on(s));
        break;
    }
    case K_ACTION:
        switch (r->id) {
        case A_UPDATE: return UPDATE_PLUGIN;
        case A_NEWS: news::refresh(); break;
        case A_CHANGELOG: info::open(info::CHANGELOG); break;
        case A_LEGAL: info::open(info::LEGAL); break;
        case A_ACCOUNT: info::open(info::ACCOUNT); break;
        default: info::open(info::ABOUT); break;
        }
    }
    return NONE;
}
} // namespace settings
