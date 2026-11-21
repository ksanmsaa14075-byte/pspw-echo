// SPDX-License-Identifier: GPL-3.0-or-later
// Layout of the ReSkate PC launcher's frame() (reference Launcher/gui_home.cpp, widgets from gui.cpp), its S() units
// scaled to 1080p by ui::S. Tiles are translucent over the photo, like the PC's rgba tiles.
#include "home.h"
#include "config.h"
#include "gfx.h"
#include "news.h"
#include "ui.h"
#include "util.h"
#include <algorithm>
#include <cstdio>
#include <map>
#include <orbis/Pad.h>

namespace home {
namespace {
using ui::S;
gfx::Image g_icon, g_avatar, g_settings, g_mods;

bool load_png(const char *path, int max_side, gfx::Image &out) {
    std::string d;
    return util::read_file(path, d) && gfx::decode_image(d.data(), d.size(), max_side, out);
}

// Black at `a` (0..1) over `c`: what ImGui draws for "black @ a" text on a solid tile.
Color shade(Color c, float a) { return {(uint8_t)(c.r * (1 - a)), (uint8_t)(c.g * (1 - a)), (uint8_t)(c.b * (1 - a))}; }

struct Layout {
    int column_x, column_w, plate_y, plate_h, mods_y, mods_h, play_y, play_h, left, left_w, lower_y, lower_h, banner_y,
        banner_h;
};

Layout layout() {
    const int m = ui::margin();
    Layout l;
    l.column_w = S(360);
    l.column_x = gfx::W - S(64) - m - l.column_w;
    l.play_h = S(150);
    l.play_y = gfx::H - S(56) - m - l.play_h;
    l.mods_h = S(116);
    l.mods_y = l.play_y - S(14) - l.mods_h;
    l.plate_y = S(52) + m;
    l.plate_h = S(58);
    l.left = S(60) + m;
    l.left_w = std::min(S(880), l.column_x - l.left - S(48));
    l.lower_h = S(104);
    l.lower_y = l.play_y + l.play_h - l.lower_h;
    l.banner_h = S(46);
    l.banner_y = l.lower_y - S(12) - l.banner_h;
    return l;
}

bool has_banner() { return !news::get().announcement.empty(); }

enum Lower { L_PROGRESS, L_FAILED, L_WARNING, L_OUTDATED, L_CHANGELOG };
Lower lower_kind(const Info &in) {
    if (in.busy) return L_PROGRESS;
    if (!in.boot_error.empty()) return L_FAILED;
    if (!in.game || !in.plugin_ok || !in.plugin_declared) return L_WARNING;
    if (news::launcher_outdated(news::get())) return L_OUTDATED;
    return L_CHANGELOG;
}

// skate.'s big tile: action-font label top left, detail bottom left, optional mark badge top right (action_tile).
void action_tile(int x, int y, int w, int h, const std::string &label, const std::string &detail, bool secondary,
                 bool focused) {
    const bool blue = !secondary;
    gfx::rough_rect(x, y, w, h, blue ? ui::BLUE : ui::CARD, 7, blue ? 255 : ui::CARD_A);
    if (focused)
        ui::focus_ring(x, y, w, h);
    gfx::text_top(gfx::action_font(), x + S(18), y + S(12), label, blue ? ui::INK : ui::TEXT, w - S(36));
    gfx::Font &b = gfx::bold_font();
    gfx::text_top(b, x + S(20), y + h - S(20) - b.size, detail, blue ? shade(ui::BLUE, 0.72f) : ui::MUTED, w - S(40));
}

void account_plate(const Layout &l, const Info &in, bool cog_focused) {
    const int x = l.column_x, y = l.plate_y, w = l.column_w, h = l.plate_h, cog_x = x + w - h;
    gfx::rough_rect(x, y, w, h, ui::CARD, 11, ui::CARD_A);
    // cog square
    if (cog_focused)
        gfx::fill(cog_x, y, h, h, ui::CARD_GREY, ui::CARD_A);
    gfx::rect(cog_x, y + S(12), 1, h - 2 * S(12), {72, 73, 76});
    const int is = S(22);
    if (g_settings.w)
        gfx::draw_image(g_settings, cog_x + (h - is) / 2, y + (h - is) / 2, is, is, ui::CARD, cog_focused ? 255 : 184);
    if (cog_focused)
        ui::focus_ring(cog_x, y, h, h);
    // avatar with the online dot
    const int a = h - 2 * S(8), ax = x + S(8), ay = y + S(8);
    if (const gfx::Image &pic = g_avatar.w ? g_avatar : g_icon; pic.w)
        gfx::draw_image(pic, ax, ay, a, a, ui::CARD);
    gfx::circle(ax + a - 2, ay + a - 2, S(6.5f), ui::CARD);
    gfx::circle(ax + a - 2, ay + a - 2, S(4.5f), ui::GOOD);
    // name and version, centred as a block
    gfx::Font &b = gfx::bold_font(), &s = gfx::small_font();
    const int tx = ax + a + S(14), top = y + (h - b.size - S(4) - s.size) / 2 - 2;
    gfx::text_top(b, tx, top, in.user.empty() ? std::string("OrbiSkate") : "Welcome, " + in.user, ui::TEXT, cog_x - tx - S(10));
    gfx::text_top(s, tx, top + b.size + S(4), "Launcher " LAUNCHER_VERSION, ui::MUTED, cog_x - tx - S(10));
}

void mods_tile(const Layout &l, const Info &in, bool focused) {
    const int x = l.column_x, y = l.mods_y, w = l.column_w, h = l.mods_h;
    gfx::rough_rect(x, y, w, h, focused ? ui::CARD_GREY : ui::CARD, 4, ui::CARD_A);
    if (focused)
        ui::focus_ring(x, y, w, h);
    const int is = S(56);
    if (g_mods.w)
        gfx::draw_image(g_mods, x + w - S(46) - is / 2, y + (h - is) / 2, is, is, ui::CARD, focused ? 140 : 77);
    gfx::Font &t = gfx::tile_font(), &s = gfx::small_font();
    const int top = y + (h - t.size - S(6) - s.size) / 2 - 2;
    gfx::text_top(t, x + S(18), top, "MOD MANAGER", ui::TEXT);
    std::string detail = in.mods_total ? std::to_string(in.mods_on) + " of " + std::to_string(in.mods_total) + " enabled"
                                       : "Browse and install from Thunderstore";
    const int dy = top + t.size + S(6), room = x + w - S(86) - (x + S(20));
    gfx::text_top(s, x + S(20), dy, detail, ui::MUTED, room);
    if (in.updates) {
        std::string mark = std::to_string(in.updates) + (in.updates == 1 ? " UPDATE" : " UPDATES");
        int bx = x + S(20) + std::min(room, gfx::text_width(s, detail)) + S(10);
        ui::badge(bx, dy + (s.size - ui::badge_height()) / 2 + 2, mark, ui::BLUE, ui::INK);
    }
}

// The bottom-left tile's frame: hand-cut tile with a coloured left edge.
void lower_frame(const Layout &l, Color edge, bool focused) {
    gfx::rough_rect(l.left, l.lower_y, l.left_w, l.lower_h, focused ? ui::CARD_GREY : ui::CARD, 9, ui::CARD_A);
    gfx::rect(l.left, l.lower_y, S(4), l.lower_h, edge);
    if (focused)
        ui::focus_ring(l.left, l.lower_y, l.left_w, l.lower_h);
}

void progress_tile(const Layout &l, const Info &in) {
    lower_frame(l, ui::BLUE, false);
    const int pad = S(20), x = l.left + pad, end = l.left + l.left_w - pad, top = l.lower_y + S(16);
    gfx::Font &hf = gfx::tile_font(), &s = gfx::small_font();
    ui::status_icon(x + S(9), top + hf.size / 2 + 2, ui::ICON_BUSY);
    std::string pct = in.job_frac >= 0 ? std::to_string((int)(in.job_frac * 100 + 0.5f)) + "%" : "";
    gfx::text_top(hf, end - gfx::text_width(hf, pct), top, pct, ui::TEXT);
    gfx::text_top(hf, x + S(28), top, in.job_title, ui::TEXT, end - x - S(28) - gfx::text_width(hf, pct) - S(12));
    const int by = top + hf.size + S(14), bh = S(12), bw = end - x;
    gfx::round_rect(x, by, bw, bh, bh / 2, ui::INK, 140);
    if (in.job_frac >= 0) {
        int fw = (int)(bw * std::min(1.0f, in.job_frac));
        if (fw > 0)
            gfx::round_rect(x, by, std::max(fw, bh), bh, bh / 2, ui::BLUE);
    } else { // unknown length: a third of the bar going back and forth
        static unsigned t;
        int span = bw - bw / 3, p = (int)(t++ % 180), off = (p < 90 ? p : 180 - p) * span / 90;
        gfx::round_rect(x + off, by, bw / 3, bh, bh / 2, ui::BLUE);
    }
    gfx::text_top(s, x, by + bh + S(10), in.job_msg, ui::MUTED, bw);
}

void state_tile(const Layout &l, bool failed, const std::string &headline, const std::string &detail, bool focused) {
    lower_frame(l, failed ? ui::DANGER : ui::WARN, focused);
    const int pad = S(20), x = l.left + pad, w = l.left_w - 2 * pad - S(28);
    gfx::Font &hf = gfx::tile_font(), &s = gfx::small_font();
    const int top = l.lower_y + S(16);
    ui::status_icon(x + S(9), top + hf.size / 2 + 2, failed ? ui::ICON_FAIL : ui::ICON_WARNING);
    gfx::text_top(hf, x + S(28), top, headline, failed ? ui::DANGER : ui::TEXT, w);
    ui::wrapped_text(s, x + S(28), top + hf.size + S(8) + gfx::ascent(s), w, detail, ui::MUTED, ui::CARD, s.size + 6, 2);
}

void changelog_tile(const Layout &l, bool focused) {
    lower_frame(l, ui::BLUE, focused);
    news::Data d = news::get();
    const int pad = S(20), x = l.left + pad, end = l.left + l.left_w - pad, w = end - x - S(30);
    gfx::Font &hf = gfx::tile_font(), &s = gfx::small_font();
    if (d.loaded) {
        const int bh = ui::badge_height(), total = bh + S(8) + hf.size + S(6) + s.size;
        int y = l.lower_y + (l.lower_h - total) / 2;
        ui::badge(x, y, "WHAT'S NEW IN V" + d.version, ui::BLUE, ui::INK);
        y += bh + S(8);
        gfx::text_top(hf, x, y - 2, "OrbiSkate " + d.version, ui::TEXT, w);
        std::string leads;
        for (size_t i = 0; i < d.notes.size() && i < 3; i++)
            leads += (i ? "   /   " : "") + d.notes[i];
        gfx::text_top(s, x, y + hf.size + S(6), leads.empty() ? std::string("No notes in this release") : leads, ui::MUTED, w);
    } else {
        const int top = l.lower_y + (l.lower_h - hf.size - S(6) - s.size) / 2;
        gfx::text_top(hf, x, top, "WHAT'S NEW", ui::TEXT);
        gfx::text_top(s, x, top + hf.size + S(6),
                      d.busy ? "Checking the update channel..." : d.failed ? "Update channel unreachable: " + d.error
                                                                           : "See what each release changed",
                      d.failed ? ui::WARN : ui::MUTED, w);
    }
    ui::arrow(end, l.lower_y + l.lower_h / 2, focused ? ui::TEXT : ui::MUTED);
}

void announcement_banner(const Layout &l, bool focused) {
    const int x = l.left, y = l.banner_y, w = l.left_w, h = l.banner_h, pad = S(16);
    gfx::rough_rect(x, y, w, h, focused ? ui::CARD_GREY : ui::CARD, 13, ui::CARD_A);
    gfx::rect(x, y, S(4), h, ui::BLUE);
    if (focused)
        ui::focus_ring(x, y, w, h);
    const int bw = ui::badge_width("NEWS"), bh = ui::badge_height();
    ui::badge(x + pad, y + (h - bh) / 2, "NEWS", ui::BLUE, ui::INK);
    gfx::Font &b = gfx::bold_font();
    gfx::text_top(b, x + pad + bw + S(12), y + (h - b.size) / 2 - 2, news::get().announcement, ui::TEXT,
                  w - 2 * pad - bw - S(12) - S(30));
    ui::arrow(x + w - pad, y + h / 2, focused ? ui::TEXT : ui::MUTED);
}
} // namespace

void init() {
    std::string jpg;
    if (util::read_file("/app0/assets/images/background.jpg", jpg))
        gfx::load_background(jpg.data(), jpg.size());
    load_png("/app0/assets/images/orbiskate_icon.png", 128, g_icon);
    load_png("/app0/assets/images/icon_settings.png", 128, g_settings);
    load_png("/app0/assets/images/icon_mods.png", 128, g_mods);
}

void load_avatar(int32_t user_id) {
    char path[96];
    snprintf(path, sizeof path, "/system_data/priv/cache/profile/0x%08X/avatar.png", (unsigned)user_id);
    load_png(path, 128, g_avatar);
}

void page_title(const std::string &text, int x, int y, gfx::Font &f) {
    // Rendered per call is too slow for a rotated bitmap: cache by size and text.
    static std::map<std::string, gfx::Image> cache;
    const std::string key = std::to_string(f.size) + ":" + text;
    auto it = cache.find(key);
    if (it == cache.end())
        it = cache.emplace(key, gfx::text_image(f, text, ui::TEXT, -4.0f, 3, 4, 128)).first;
    const gfx::Image &im = it->second; // centred on the unrotated text's centre
    const int cx = x + gfx::text_width(f, text) / 2, cy = y + f.size * 3 / 4;
    gfx::draw_image(im, cx - im.w / 2, cy - im.h / 2, im.w, im.h, ui::TILE);
}

info::Screen opens(int target, const Info &in) {
    if (target == NEWS)
        return info::NEWS;
    if (target != LOWER)
        return info::NONE;
    switch (lower_kind(in)) {
    case L_CHANGELOG: return info::CHANGELOG;
    case L_OUTDATED: return info::ABOUT;
    default: return info::NONE;
    }
}

int move(int sel, unsigned b, const Info &in) {
    const bool banner = has_banner(), lower = opens(LOWER, in) != info::NONE;
    if (b & ORBIS_PAD_BUTTON_UP) {
        if (sel == MODS) return SETTINGS;
        if (sel == PLAY) return MODS;
        if (sel == LOWER && banner) return NEWS;
    }
    if (b & ORBIS_PAD_BUTTON_DOWN) {
        if (sel == SETTINGS) return MODS;
        if (sel == MODS) return PLAY;
        if (sel == NEWS && lower) return LOWER;
    }
    if (b & ORBIS_PAD_BUTTON_LEFT && (sel == SETTINGS || sel == MODS || sel == PLAY)) {
        if (lower && (sel == PLAY || !banner)) return LOWER;
        if (banner) return NEWS;
    }
    if (b & ORBIS_PAD_BUTTON_RIGHT && (sel == NEWS || sel == LOWER))
        return sel == NEWS ? MODS : PLAY;
    // a tile that went away (news fetched again, state changed) hands the cursor back to PLAY
    if ((sel == NEWS && !banner) || (sel == LOWER && !lower))
        return PLAY;
    return sel;
}

void draw(int sel, const Info &in) {
    const Layout l = layout();
    page_title("ORBISKATE", S(56) + ui::margin(), S(46) + ui::margin(), gfx::brand_font());
    account_plate(l, in, sel == SETTINGS);
    mods_tile(l, in, sel == MODS);

    std::string label = "PLAY", detail = "Ready   /   " GAME_TITLE_ID;
    if (in.busy)
        label = "CANCEL", detail = in.job_msg;
    else if (!in.game)
        label = "INSTALL", detail = "Download and install skate. (~15 GB)";
    else if (!in.plugin_ok)
        detail = "Installs the OrbiSkate plugin first";
    else if (!in.plugin_declared)
        detail = "Adds the plugin to plugins.ini first";
    action_tile(l.column_x, l.play_y, l.column_w, l.play_h, label, detail, in.busy, sel == PLAY);

    if (has_banner())
        announcement_banner(l, sel == NEWS);
    switch (lower_kind(in)) {
    case L_PROGRESS: progress_tile(l, in); break;
    case L_FAILED: state_tile(l, true, "Something went wrong", in.boot_error, sel == LOWER); break;
    case L_WARNING:
        if (!in.game)
            state_tile(l, false, "skate. is not installed", "INSTALL downloads the game and installs it with the plugin.", false);
        else if (!in.plugin_ok)
            state_tile(l, false, "OrbiSkate plugin missing", "PLAY downloads it from the release channel first.", false);
        else
            state_tile(l, false, "Plugin not declared", "PLAY adds it under [" GAME_TITLE_ID "] in plugins.ini.", false);
        break;
    case L_OUTDATED:
        state_tile(l, false, "Launcher " + news::get().launcher_version + " is out",
                   "You have " LAUNCHER_VERSION ". Install the new package over this one.", sel == LOWER);
        break;
    case L_CHANGELOG: changelog_tile(l, sel == LOWER); break;
    }
}
} // namespace home
