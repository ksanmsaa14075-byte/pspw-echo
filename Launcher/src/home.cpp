// SPDX-License-Identifier: GPL-3.0-or-later
// Layout from the ReSkate PC launcher (reference Launcher/gui_home.cpp) and the OrbiSkate launcher screenshot, in 1080p
// pixels. Panels are translucent over the photo (gfx::fill), like the PC's rgba tiles.
#include "home.h"
#include "config.h"
#include "gfx.h"
#include "news.h"
#include "ui.h"
#include "util.h"
#include <algorithm>
#include <map>
#include <math.h>

namespace home {
namespace {
const Color PLATE = {44, 47, 49};
constexpr int TILE_A = 240, PLATE_A = 240;

gfx::Image g_icon, g_settings, g_mods, g_refresh, g_logo;
int g_logo_w; // width of the unrotated wordmark, to position it

bool load_png(const char *path, int max_side, gfx::Image &out) {
    std::string d;
    return util::read_file(path, d) && gfx::decode_image(d.data(), d.size(), max_side, out);
}

// A white refresh arrow (the update tile's glyph; the PC launcher has none): ring with a gap and an arrow head.
gfx::Image make_refresh(int n) {
    gfx::Image im;
    im.w = im.h = n;
    im.rgba.assign((size_t)n * n * 4, 0);
    const float c = n * 0.5f, r = n * 0.36f, th = n * 0.085f, pi = 3.14159265f;
    const float gap0 = -0.5f * pi, gap1 = -0.05f * pi; // gap on the upper right, the head sits at its end
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            float dx = x + 0.5f - c, dy = y + 0.5f - c, d = sqrtf(dx * dx + dy * dy), ang = atan2f(dy, dx);
            float cov = std::max(0.0f, std::min(1.0f, th - fabsf(d - r) + 0.5f));
            if (ang > gap0 && ang < gap1)
                cov = 0;
            // arrow head: triangle at angle gap1, pointing along the tangent (clockwise, towards the gap start)
            float hx = c + r * cosf(gap1), hy = c + r * sinf(gap1), tx = -sinf(gap1), ty = cosf(gap1);
            float u = (x + 0.5f - hx) * tx + (y + 0.5f - hy) * ty, v = (x + 0.5f - hx) * cosf(gap1) + (y + 0.5f - hy) * sinf(gap1);
            float hl = n * 0.22f, hw = n * 0.2f; // length along the tangent (backwards), half width across
            if (u < n * 0.05f && u > -hl && fabsf(v) < hw * (u + hl) / hl)
                cov = 1;
            uint8_t *o = &im.rgba[((size_t)y * n + x) * 4];
            o[0] = o[1] = o[2] = 255;
            o[3] = (uint8_t)(cov * 255);
        }
    return im;
}

void tile_box(int x, int y, int w, int h, bool selected) {
    gfx::fill(x, y, w, h, ui::TILE, TILE_A);
    if (selected)
        gfx::outline(x, y, w, h, ui::TEXT, 3);
}

// A tile: heading (+ optional detail) on the left, glyph on the right.
void tile(int x, int y, int w, int h, const char *label, const std::string &detail, const gfx::Image *icon, bool sel,
          bool disabled = false) {
    tile_box(x, y, w, h, sel);
    Color fg = disabled ? ui::MUTED : ui::TEXT;
    gfx::Font &f = gfx::tile_font();
    if (detail.empty())
        gfx::text(f, x + 34, y + h / 2 + 11, label, fg, ui::TILE);
    else {
        gfx::text(f, x + 34, y + 52, label, fg, ui::TILE);
        gfx::text(gfx::small_font(), x + 34, y + 92, detail, ui::MUTED, ui::TILE, w - 160);
    }
    if (icon) {
        const int s = 56;
        gfx::draw_image(*icon, x + w - 66 - s / 2, y + (h - s) / 2, s, s, ui::TILE, disabled ? 80 : (sel ? 255 : 190));
    }
}
} // namespace

void init() {
    std::string jpg;
    if (util::read_file("/app0/assets/images/background.jpg", jpg))
        gfx::load_background(jpg.data(), jpg.size());
    load_png("/app0/assets/images/orbiskate_icon.png", 128, g_icon);
    load_png("/app0/assets/images/icon_settings.png", 128, g_settings);
    load_png("/app0/assets/images/icon_mods.png", 128, g_mods);
    g_refresh = make_refresh(128);
    g_logo_w = gfx::text_width(gfx::brand_font(), "OrbiSkate");
    g_logo = gfx::text_image(gfx::brand_font(), "OrbiSkate", ui::TEXT, -4.0f, 3, 4, 128);
}

void page_title(const std::string &text, int x, int y) {
    // Rendered per call is too slow for a rotated bitmap: cache by text.
    static std::map<std::string, gfx::Image> cache;
    auto it = cache.find(text);
    if (it == cache.end())
        it = cache.emplace(text, gfx::text_image(gfx::brand_font(), text, ui::TEXT, -4.0f, 3, 4, 128)).first;
    gfx::draw_image(it->second, x, y, it->second.w, it->second.h, ui::TILE);
}

void draw(int sel, const Info &in) {
    const int m = ui::margin();
    // ---- name plate ----
    std::string welcome = in.user.empty() ? std::string("OrbiSkate") : "Welcome, " + in.user;
    std::string ver = "Launcher " LAUNCHER_VERSION;
    int tx = 70 + m + 14 + 69 + 18;
    int pw = std::max(461, tx - (70 + m) + std::max(gfx::text_width(gfx::body_font(), welcome), gfx::text_width(gfx::small_font(), ver)) + 34);
    gfx::fill(70 + m, 37 + m, pw, 96, PLATE, PLATE_A);
    if (g_icon.w)
        gfx::draw_image(g_icon, 84 + m, 50 + m, 69, 69, PLATE);
    gfx::text(gfx::body_font(), tx, 80 + m, welcome, ui::TEXT, PLATE, pw - (tx - 70 - m) - 20);
    gfx::text(gfx::small_font(), tx, 115 + m, ver, ui::MUTED, PLATE);

    // ---- wordmark ----
    if (g_logo.w)
        gfx::draw_image(g_logo, 70 + m + g_logo_w / 2 - g_logo.w / 2, 226 + m - g_logo.h / 2, g_logo.w, g_logo.h, ui::TILE);
    else
        gfx::text(gfx::title_font(), 70 + m, 250 + m, "ORBISKATE", ui::TEXT, ui::TILE);

    // ---- STATUS panel ----
    const int sx = 70 + m, sy = 316 + m, sw = 650, sh = 322;
    gfx::fill(sx, sy, sw, sh, ui::TILE, TILE_A);
    const bool ready = in.game && in.plugin_ok && in.plugin_declared;
    Color accent = ready ? ui::BLUE : ui::WARN;
    gfx::rect(sx, sy, 5, sh, accent);
    const int x = sx + 38;
    gfx::text(gfx::tile_font(), x, sy + 58, "STATUS", ui::TEXT, ui::TILE);
    int hw = gfx::text_width(gfx::tile_font(), "STATUS");
    const char *state = !in.game ? "- Game not installed" : !in.plugin_ok ? "- Plugin not installed" : !in.plugin_declared ? "- Plugin not declared yet" : "- Ready";
    gfx::text(gfx::small_font(), x + hw + 20, sy + 56, state, ready ? ui::GOOD : ui::WARN, ui::TILE);
    gfx::text(gfx::body_font(), x, sy + 120, GAME_TITLE_ID, ui::TEXT, ui::TILE);
    int iw = gfx::text_width(gfx::body_font(), GAME_TITLE_ID);
    gfx::text(gfx::small_font(), x + iw + 20, sy + 118, in.game ? "installed" : "not installed", in.game ? ui::GOOD : ui::WARN, ui::TILE);
    gfx::text(gfx::small_font(), x, sy + 169, "Required Fw 9.00+, GoldHEN", ui::TEXT, ui::TILE);
    const char *pl = !in.plugin_ok ? "OrbiSkate plugin: not installed" : in.plugin_declared ? "OrbiSkate plugin: installed" : "OrbiSkate plugin: installed, not in plugins.ini";
    gfx::text(gfx::small_font(), x, sy + 215, pl, in.plugin_ok && in.plugin_declared ? ui::GOOD : ui::WARN, ui::TILE, sw - 60);
    gfx::text(gfx::small_font(), x, sy + 261, std::to_string(in.mods) + " mod" + (in.mods == 1 ? "" : "s") + " in " MODS_DIR, ui::TEXT, ui::TILE, sw - 60);
    // NEWS card under it (the PC launcher's announcement card)
    news::draw_banner(sx, sy + sh + 20, sw);
    if (!in.boot_error.empty())
        gfx::text(gfx::small_font(), sx, sy + sh + 160, in.boot_error, ui::DANGER, ui::TILE, sw);

    // ---- tile column ----
    const int tx0 = 1141 - m, w = 732;
    const int y0 = 480 - m;
    news::Data d = news::get();
    std::string upd = !in.plugin_ok ? "Install the OrbiSkate plugin"
                      : d.loaded     ? (news::launcher_outdated(d) ? "Launcher " + d.launcher_version + " is available" : "Latest plugin " + d.version)
                      : d.busy       ? "Checking the update channel..."
                                     : "Update channel unreachable";
    tile(tx0, y0, w, 118, "SETTINGS", "", &g_settings, sel == SETTINGS);
    tile(tx0, y0 + 126, w, 118, "MOD MANAGER", std::to_string(in.mods) + " installed - the game does not load mods yet", &g_mods,
         sel == MODS);
    tile(tx0, y0 + 252, w, 118, in.plugin_ok ? "UPDATE" : "INSTALL PLUGIN", upd, &g_refresh, sel == UPDATE);
    // PLAY: the big one
    const int py = y0 + 378, ph = 138;
    tile_box(tx0, py, w, ph, sel == PLAY);
    gfx::text(gfx::action_font(), tx0 + 34, py + 56, in.game ? "PLAY" : "INSTALL GAME", ui::TEXT, ui::TILE);
    gfx::text(gfx::small_font(), tx0 + 34, py + 102, in.game ? "Launch " GAME_TITLE_ID : "Download and install at once (~15 GB)", ui::MUTED, ui::TILE, w - 70);
}
} // namespace home
