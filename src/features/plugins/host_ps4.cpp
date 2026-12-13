// SPDX-License-Identifier: GPL-3.0-or-later
// ReSkate's plugin host (Extension/Plugins/plugin_host.h, built from the submodule) on the console: the whole reskate.*
// API as ReSkate has it, driven as plugin_runtime.cpp drives it on PC. Discovery as plugin_discovery.cpp (the enabled
// mods with a reskate-plugin.json), the Environment from OrbiSkate's features, the Game in game_ps4.cpp, and the menu's
// MODS > PLUGINS tab drawing the plugins' pages and panels (plugin_ui.h) with the menu's own widgets.
//
// Every call into the host runs on a 4 MiB stack of its own, on the game thread: ReSkate compiles a plugin's Luau when
// it loads it, and Luau's parser recurses deeper than the game thread's stack holds. Config key `plugins`.
#include "Extension/Plugins/plugin_approval.h"
#include "Extension/Plugins/plugin_host.h"
#include "Extension/Plugins/plugin_manifest.h"
#include "Extension/Plugins/plugin_ui.h"
#include "Engine/Game/Build/20260929/ui_textures.h"
#include "features/mods/enabled.h"
extern "C" {
#include "core/config.h"
#include "features/console/console.h"
#include "features/online/online.h"
#include "features/plugins/plugins.h"
#include "modmerge/modmerge.h"
#include "features/skater/score_hud.h"
#include "features/skater/skater_api.h"
#include "plugin/notify.h"
void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
uint64_t sceKernelGetProcessTime(void);
bool mm_heap_init(void);
}
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

namespace dp = dingosdk::plugins;
namespace ui = dingosdk::plugin_ui;
namespace fs = std::filesystem;

dp::Game &ps4_game();  // game_ps4.cpp
void ps4_game_tick();  // game_ps4.cpp

#ifndef RS_PLUGIN_DATA
#define RS_PLUGIN_DATA "/data/OrbiSkate/plugins" // a plugin's storage.json and data/ (ReSkate's mods/plugin_data/<id>)
#endif

// fn(arg) with rsp at `top` (16-byte aligned), back on the caller's stack after. fn throws nothing.
extern "C" void rs_on_stack(void (*fn)(void *), void *arg, void *top);
asm(R"(
    .text
    .globl rs_on_stack
    .type rs_on_stack,@function
rs_on_stack:
    push %rbp
    mov %rsp, %rbp
    mov %rdx, %rsp
    mov %rdi, %rax
    mov %rsi, %rdi
    call *%rax
    mov %rbp, %rsp
    pop %rbp
    ret
    .size rs_on_stack, .-rs_on_stack
)");

namespace {
double now_ms() { return static_cast<double>(sceKernelGetProcessTime()) / 1000.0; }

// f() on the host's stack; the exception it threw, as text ("" when none).
template <class F> std::string on_host_stack(F &&f) {
    static char *stack = new char[4u << 20];
    struct Call {
        F *f;
        std::string error;
    } call{&f, {}};
    void *top = reinterpret_cast<void *>((reinterpret_cast<std::uintptr_t>(stack) + (4u << 20)) & ~std::uintptr_t{15});
    rs_on_stack(
        [](void *p) {
            auto &c = *static_cast<Call *>(p);
            try {
                (*c.f)();
            } catch (const std::exception &e) {
                c.error = e.what();
                if (c.error.empty()) c.error = "exception";
            } catch (...) {
                c.error = "unknown exception";
            }
        },
        &call, top);
    return call.error;
}

// The skater as plugins see it, sampled each tick from its root transform (no velocity is read: the speeds are the
// root's moves over the tick's time, and a move faster than 150 m/s is a teleport, not a speed).
struct SkaterSample {
    bool have = false, airborne = false;
    float at[3]{}, heading = 0, speed = 0, vertical = 0;
    double ms = 0, air_from = 0;
} g_skater;

void sample_skater() {
    float m[16];
    const double now = now_ms();
    if (!rs_skater_transform(m) || (m[12] == 0 && m[13] == 0 && m[14] == 0)) {
        g_skater = {};
        return;
    }
    auto &s = g_skater;
    if (s.have && now > s.ms) {
        const double dt = (now - s.ms) / 1000;
        const float dx = m[12] - s.at[0], dy = m[13] - s.at[1], dz = m[14] - s.at[2];
        const bool jumped = std::sqrt(dx * dx + dy * dy + dz * dz) / dt > 150;
        s.speed = jumped ? 0 : static_cast<float>(std::sqrt(dx * dx + dz * dz) / dt);
        s.vertical = jumped ? 0 : static_cast<float>(dy / dt);
    }
    s.at[0] = m[12], s.at[1] = m[13], s.at[2] = m[14];
    if (std::sqrt(m[8] * m[8] + m[10] * m[10]) > 0.01f) s.heading = std::atan2(m[8], m[10]); // forward = (sin h, 0, cos h)
    const auto state = rs_skater_physics_state();
    const bool airborne = state == 200 || state == 201;
    if (airborne && !s.airborne) s.air_from = now;
    s.airborne = airborne;
    s.ms = now;
    s.have = true;
}

class Ps4Environment final : public dp::Environment {
public:
    void log(dp::LogLevel level, std::string_view text) override {
        rs_log("OrbiSkate: plugins: %s%.*s", level == dp::LogLevel::error ? "error: " : level == dp::LogLevel::warn ? "warning: " : "",
               static_cast<int>(text.size()), text.data());
    }
    void console(std::string_view text) override { console_print(std::string(text).c_str()); }
    double now_ms() override { return ::now_ms(); }
    // An enabled mod is the player's yes (no approval card on the console): what discovery could read runs.
    std::optional<bool> approved(const dp::Candidate &candidate) override { return candidate.sources != nullptr; }
    fs::path storage_root() override { return RS_PLUGIN_DATA; }
    bool builtin_command(std::string_view word) override { return console_builtin(std::string(word).c_str()) != 0; }
    std::optional<dp::SkaterState> skater() override {
        if (!g_skater.have) return std::nullopt;
        dp::SkaterState s;
        s.position = {g_skater.at[0], g_skater.at[1], g_skater.at[2]};
        s.heading = g_skater.heading;
        s.speed = g_skater.speed;
        s.vertical = g_skater.vertical;
        s.airborne = g_skater.airborne;
        s.air_time = g_skater.airborne ? static_cast<float>((g_skater.ms - g_skater.air_from) / 1000) : 0;
        return s;
    }
    dp::Teleport teleport(std::string_view, const dp::Vec3 &at, float heading, std::optional<bool>) override {
        if (!rs_skater_teleport_ready() || !g_skater.have) return dp::Teleport::unavailable;
        rs_skater_teleport_heading(at[0], at[1], at[2], heading);
        return dp::Teleport::sent;
    }
    std::optional<dp::ScoreState> score() override { return score_now; }
    void toast(std::string_view plugin, dp::LogLevel, std::string_view text) override {
        rs_notify((std::string(plugin) + ": " + std::string(text)).c_str());
    }
    std::vector<dp::ModInfo> mods() override { return mods_; }
    // plugin_runtime.cpp session(): the local player first; a player's id is its account id. OrbiSkate's sessions are
    // a player's lobby on the relay, never a dedicated server's.
    dp::SessionState session() override {
        const double now = ::now_ms();
        if (now < next_session_) return session_;
        next_session_ = now + 250;
        session_ = {};
        const int me = online_slot();
        if (me < 0) return session_;
        OnlineMember m[ONLINE_MEMBERS_MAX];
        const int count = online_members(m, ONLINE_MEMBERS_MAX);
        for (int pass = 0; pass < 2; ++pass)
            for (int i = 0; i < count; ++i)
                if (m[i].connected && m[i].account_id && (m[i].slot == me) == (pass == 0))
                    session_.players.push_back({m[i].account_id, m[i].name, m[i].slot == me, m[i].host != 0});
        session_.active = !session_.players.empty() && session_.players.front().me;
        if (!session_.active) session_.players.clear();
        return session_;
    }
    void publish_layers(std::vector<ui::Layer> layers) override { ui::publish_layers(std::move(layers)); }
    bool panels_shown() override { return ui::panels_shown(); }
    std::string shown_page() override { return ui::shown_page(); }
    void publish_pages(std::vector<ui::PageEntry> pages) override { ui::publish_pages(std::move(pages)); }
    void publish_panels(std::vector<ui::Panel> panels) override { ui::publish_panels(std::move(panels)); }
    std::vector<ui::Action> take_actions() override { return ui::take_actions(); }
    dp::Game &game() override { return ps4_game(); }

    std::optional<dp::ScoreState> score_now; // read each tick while a plugin wants tricks
    std::vector<dp::ModInfo> mods_;

private:
    dp::SessionState session_;
    double next_session_ = 0;
};

// plugin_discovery.cpp, over the mods the launcher enabled.
std::vector<dp::Candidate> discover(std::vector<dp::ModInfo> &mods) {
    std::vector<dp::Candidate> found;
    for (const auto &name : enabled_mods()) {
        const fs::path dir = fs::path(RS_MODS_DIR) / name;
        mods.push_back({name, name, true, {}, {}});
        std::error_code code;
        if (!fs::is_regular_file(dir / dp::manifest_file, code)) continue;
        auto snapshot = dp::plugin_snapshot(dir);
        dp::Candidate c{name, dir, snapshot.fingerprint, dp::check_package_files(dir), snapshot.fingerprint, std::move(snapshot.sources)};
        if (!snapshot.error.empty()) c.refusal += (c.refusal.empty() ? "" : "; ") + ("plugin source snapshot: " + snapshot.error);
        found.push_back(std::move(c));
    }
    return found;
}

Ps4Environment *g_env;
dp::Host *g_host; // left to the process's end, as plugin_runtime.cpp's
bool g_stopped;
double g_last_tick;

// The score HUD's trick watch (score_hud.c, ReSkate's trick_watch.cpp) to the plugins: a trick started when the HUD's
// action comes on, landed or broken when its counts move.
struct Watch {
    bool seen = false, action = false;
    uint32_t landed = 0, broken = 0;
    dp::Vec3 started_at{};
    double started_ms = 0;
    std::string last_name;
} g_watch;

void read_tricks() {
    RsScoreHud hud;
    rs_score_hud(&hud);
    if (!hud.ready) {
        g_env->score_now.reset();
        return;
    }
    const auto says_manual = [](const char *text) {
        std::string lower(text);
        for (auto &c : lower) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
        return lower.find("manual") != std::string::npos;
    };
    g_env->score_now = dp::ScoreState{hud.line_score, hud.multiplier, hud.action != 0, hud.header, hud.descriptor,
                                      hud.action && (says_manual(hud.header) || says_manual(hud.descriptor)), 0};
    if (hud.header[0]) g_watch.last_name = hud.header;
    const dp::Vec3 here = {g_skater.at[0], g_skater.at[1], g_skater.at[2]};
    if (!std::exchange(g_watch.seen, true)) { // counts from before a plugin wanted tricks are not news
        g_watch.landed = hud.landed, g_watch.broken = hud.broken, g_watch.action = hud.action;
        return;
    }
    if (hud.action && !g_watch.action) {
        g_watch.started_at = here, g_watch.started_ms = now_ms();
        dp::TrickNews news;
        news.kind = dp::TrickNews::Kind::started;
        news.started_at = here;
        g_host->trick(news);
    }
    g_watch.action = hud.action;
    if (hud.broken != g_watch.broken) {
        g_watch.broken = hud.broken;
        dp::TrickNews news;
        news.kind = dp::TrickNews::Kind::broken;
        news.reason = hud.slam ? "slam" : "wipeout";
        g_host->trick(news);
    }
    if (hud.landed != g_watch.landed) {
        g_watch.landed = hud.landed;
        dp::TrickNews news;
        news.kind = dp::TrickNews::Kind::landed;
        news.points = hud.last_points, news.multiplier = hud.last_multiplier;
        news.started_at = g_watch.started_at, news.landed_at = here;
        news.ms = now_ms() - g_watch.started_ms;
        news.name = g_watch.last_name;
        g_host->trick(news);
    }
}

void stop(const std::string &why) {
    rs_log("OrbiSkate: plugins: %.200s, plugins stopped", why.c_str());
    g_stopped = true;
    if (g_host) on_host_stack([] { g_host->shutdown(); });
}

// The menu's widgets for the page shown (menu thread): what each one's id stands for.
struct Target {
    std::string plugin, panel, widget;
    int choice; // a choice's number (from 1) for tabs, buttons, dropdown and list; 0 for the others
};
std::vector<Target> g_targets;
} // namespace

extern "C" void plugins_tick(void) {
    if (g_stopped || !cfg_enabled("plugins")) return;
    if (!g_host) {
        if (!mm_heap_init()) return stop("the mods' heap is not there");
        g_env = new Ps4Environment;
        std::vector<dp::Candidate> found;
        dp::Limits limits; // the mods' heap is 96 MiB for every plugin and the merge together
        limits.memory = 32u << 20;
        limits.sound_bytes = 16u << 20;
        limits.clip_bytes = 16u << 20;
        limits.file_bytes = 8u << 20;
        const auto error = on_host_stack([&] {
            found = discover(g_env->mods_);
            g_host = new dp::Host(*g_env, dp::Side::client, limits);
            g_host->apply(found);
        });
        rs_log("OrbiSkate: plugins: %zu found in the enabled mods", found.size());
        if (!error.empty()) return stop(error);
        g_last_tick = now_ms();
    }
    sample_skater();
    ps4_game_tick();
    const double now = now_ms(), dt = now - g_last_tick;
    g_last_tick = now;
    const auto error = on_host_stack([&] {
        g_host->set_level(rs_skater_map());
        if (g_host->wants_tricks()) read_tricks();
        else g_env->score_now.reset(), g_watch.seen = false;
        g_host->tick(dt);
    });
    if (!error.empty()) stop(error);
}

// console_tick (game thread): the line again, to the host's own parser (1 to 3 words of a plugin's command, then its
// arguments). The console split it on spaces, so quotes are gone. 0 when no plugin has the command.
extern "C" int plugins_console(int argc, char **argv) {
    if (!g_host || g_stopped || argc < 1) return 0;
    std::string line;
    for (int i = 0; i < argc; ++i) line += (i ? " " : "") + std::string(argv[i]);
    bool ran = false;
    const auto error = on_host_stack([&] { ran = g_host->run_console(line); });
    if (!error.empty()) stop(error);
    return ran;
}

extern "C" int plugins_pages(int *plugin, char (*titles)[32], int most) {
    const auto pages = ui::latest_pages();
    int n = 0;
    for (; n < most && n < static_cast<int>(pages->size()); ++n) {
        plugin[n] = n;
        std::snprintf(titles[n], 32, "%s", (*pages)[n].title.c_str());
    }
    return n;
}

// A plugin's page in the menu's widgets: its page first (the widgets before its first card go in a card of the page's
// title, menu.cpp), then each of its panels as a card. What the menu has no widget for shows as text: a bar its value,
// a text line or a colour what it holds. ponytail: a folded section shows open; the page's tabs, a dropdown and a list
// are a button a choice. Menu thread.
extern "C" int plugins_page(int plugin, RsPageWidget *out, int most) {
    const auto pages = ui::latest_pages();
    if (plugin < 0 || plugin >= static_cast<int>(pages->size())) return 0;
    const std::string id = (*pages)[plugin].plugin;
    ui::note_page_shown(id);
    const auto panels = ui::latest_panels();
    std::vector<const ui::Panel *> mine;
    for (const auto &p : *panels)
        if (p.plugin == id && !p.screen && p.page) mine.insert(mine.begin(), &p);
        else if (p.plugin == id && !p.screen) mine.push_back(&p);
    if (mine.empty()) return -1; // built within 100 ms of being shown
    g_targets.clear();
    int n = 0;
    const auto add = [&](int kind, const std::string &text, const std::string &help = {}) -> RsPageWidget * {
        if (n >= most) return nullptr;
        RsPageWidget &w = out[n++];
        std::memset(&w, 0, sizeof(w));
        w.kind = kind;
        std::snprintf(w.text, sizeof(w.text), "%s", text.c_str());
        std::snprintf(w.help, sizeof(w.help), "%s", help.c_str());
        return &w;
    };
    const auto target = [&](RsPageWidget *w, const ui::Panel &p, const std::string &widget, int choice) {
        if (!w) return;
        std::snprintf(w->id, sizeof(w->id), "%zu", g_targets.size());
        g_targets.push_back({p.plugin, p.title, widget, choice});
    };
    using K = ui::Widget::Kind;
    for (const auto *p : mine) {
        if (!p->page) add(RS_PW_CARD, p->title);
        for (const auto &x : p->widgets) {
            switch (x.kind) {
            case K::heading: add(RS_PW_HEADING, x.text); break;
            case K::label: add(RS_PW_LABEL, x.text); break;
            case K::separator: add(RS_PW_SEPARATOR, {}); break;
            case K::note: add(RS_PW_NOTE, x.text); break;
            case K::warn: add(RS_PW_WARN, x.text); break;
            case K::info: add(RS_PW_INFO, x.text, x.help); break;
            case K::card:
            case K::section: add(RS_PW_CARD, x.text, x.kind == K::card ? x.help : std::string()); break;
            case K::toggle:
                if (auto *w = add(RS_PW_TOGGLE, x.text, x.help)) w->on = x.on, target(w, *p, x.id, 0);
                break;
            case K::button: target(add(RS_PW_BUTTON, x.text), *p, x.id, 0); break;
            case K::slider:
            case K::stepper:
                if (auto *w = add(RS_PW_SLIDER, x.text, x.kind == K::stepper ? x.help : std::string())) {
                    w->value = x.value, w->low = x.minimum, w->high = x.maximum;
                    w->step = x.step > 0 ? x.step : (x.maximum - x.minimum) / 100;
                    // ReSkate's slider format has one %f or %d (plugin_api_ui.cpp slider_format); the menu prints a float.
                    std::string format = x.format.empty() ? "%.2f" : x.format;
                    for (std::size_t i = 0; i + 1 < format.size(); ++i)
                        if (format[i] == '%' && format[i + 1] == '%') ++i;
                        else if (format[i] == '%') {
                            const auto d = format.find_first_of("df", i + 1);
                            if (d != std::string::npos && format[d] == 'd') format.replace(i, d - i + 1, "%.0f");
                            break;
                        }
                    std::snprintf(w->format, sizeof(w->format), "%s", format.c_str());
                    target(w, *p, x.id, 0);
                }
                break;
            case K::tabs:
            case K::buttons:
            case K::dropdown:
            case K::list:
                if (!x.text.empty()) add(RS_PW_LABEL, x.text);
                for (std::size_t i = 0; i < x.choices.size(); ++i) {
                    const bool lit = x.chosen == static_cast<int>(i) + 1;
                    target(add(RS_PW_BUTTON, (lit ? "> " : "") + x.choices[i]), *p, x.id, static_cast<int>(i) + 1);
                }
                break;
            case K::bar: {
                char value[48];
                std::snprintf(value, sizeof(value), x.format.empty() ? "%.0f" : "%.2f", x.value);
                add(RS_PW_INFO, x.text, value);
                break;
            }
            case K::text: add(RS_PW_INFO, x.text, x.input); break;
            case K::colour: {
                char rgb[16];
                std::snprintf(rgb, sizeof(rgb), "#%02x%02x%02x", static_cast<int>(x.colour[0] * 255), static_cast<int>(x.colour[1] * 255),
                              static_cast<int>(x.colour[2] * 255));
                add(RS_PW_INFO, x.text, rgb);
                break;
            }
            }
        }
    }
    return n;
}

static void act(const char *id, int on, float value) {
    const auto at = std::strtoul(id, nullptr, 10);
    if (at >= g_targets.size()) return;
    const auto &t = g_targets[at];
    ui::Action action;
    action.plugin = t.plugin, action.panel = t.panel, action.widget = t.widget;
    action.on = on != 0, action.value = value, action.chosen = t.choice;
    ui::act(std::move(action));
}

extern "C" void plugins_page_act(const char *id, int on) { act(id, on, 0); }
extern "C" void plugins_page_set(const char *id, float value) { act(id, 0, value); }

// The game's pictures (draw_game_image on PC), read by modmerge_ui_images: drawn as game_images.cpp draws them, the
// loading board and an icon of the customization menu always contained.
static bool game_image(const ui::Shape &s, RsShape &o) {
    namespace tx = dingosdk::game::build::v20260929::ui_textures;
    const auto &p = s.points;
    if (p.size() < 2) return false;
    const auto at = std::find(ui::game_images.begin(), ui::game_images.end(), s.text) - ui::game_images.begin();
    int w = 0, h = 0;
    if (!modmerge_ui_image(static_cast<int>(at), &w, &h)) return false;
    o.kind = RS_SH_IMAGE, o.image = static_cast<int>(at), o.fit = at >= 13 ? 0 : s.fit, o.edge = s.edge;
    o.x0 = p[0][0], o.y0 = p[0][1], o.x1 = p[1][0], o.y1 = p[1][1];
    const tx::Texture *t = s.text == "brush_bar" ? &tx::brush_bar : s.text == "streak" ? &tx::streak : s.text == "rough_tile" ? &tx::rough_tile : nullptr;
    const tx::Region body = t ? t->body : tx::Region{};
    o.body[0] = body.left, o.body[1] = body.top, o.body[2] = body.right, o.body[3] = body.bottom, o.slice = t ? t->slice : 0.f;
    return true;
}

// Until then (or a picture the console cannot read): the bars and tiles become their colour's rectangle, the stat icons a dot,
// the THRASHER logo its name; the rest is left out.
static bool game_image_stand_in(const ui::Shape &s, RsShape &o) {
    if (game_image(s, o)) return true;
    const auto &p = s.points;
    if (p.size() < 2) return false;
    o.x0 = p[0][0], o.y0 = p[0][1], o.x1 = p[1][0], o.y1 = p[1][1];
    const std::string_view name = s.text;
    if (name == "brush_bar" || name == "rough_tile" || name == "streak" || name == "loading_board") {
        o.kind = RS_SH_RECT, o.fill = 1;
        return true;
    }
    if (name == "thrasher") {
        o.kind = RS_SH_TEXT, o.font = 3, o.align = 1, o.size = (o.y1 - o.y0) * 0.6f;
        o.x0 = (o.x0 + o.x1) * 0.5f, o.y0 += (o.y1 - o.y0 - o.size) * 0.5f;
        std::snprintf(o.text, sizeof(o.text), "THRASHER");
        return true;
    }
    if (name == "scratches") return false; // a texture over a tile: nothing to stand in for
    o.kind = RS_SH_CIRCLE, o.fill = 1;      // the icons
    const float w = o.x1 - o.x0, h = o.y1 - o.y0;
    o.x0 += w * 0.5f, o.y0 += h * 0.5f, o.x1 = (w < h ? w : h) * 0.35f;
    return true;
}

extern "C" int plugins_shapes(RsShape *out, int most) {
    const auto layers = ui::latest_layers();
    if (!layers) return 0;
    using K = ui::Shape::Kind;
    int n = 0;
    for (const auto &layer : *layers)
        for (const auto &s : layer.shapes) {
            if (n >= most) return n;
            RsShape &o = out[n];
            std::memset(&o, 0, sizeof(o));
            o.colour = s.style.colour, o.fill = s.style.fill, o.align = s.style.align, o.font = s.style.font, o.shadow = s.style.shadow;
            o.thickness = s.style.thickness, o.rounding = s.style.rounding, o.size = s.style.size, o.wrap = s.style.wrap;
            const auto &p = s.points;
            bool keep = false;
            switch (s.kind) {
            case K::rect:
            case K::rough_rect:
            case K::clip:
            case K::line:
                if (p.size() < 2) break;
                o.kind = s.kind == K::line ? RS_SH_LINE : s.kind == K::clip ? RS_SH_CLIP : RS_SH_RECT;
                o.fill = s.kind == K::rough_rect ? 1 : o.fill;
                o.x0 = p[0][0], o.y0 = p[0][1], o.x1 = p[1][0], o.y1 = p[1][1];
                keep = true;
                break;
            case K::unclip: o.kind = RS_SH_UNCLIP, keep = true; break;
            case K::circle:
                if (p.empty()) break;
                o.kind = RS_SH_CIRCLE, o.x0 = p[0][0], o.y0 = p[0][1], o.x1 = s.radius;
                keep = true;
                break;
            case K::text:
                if (p.empty()) break;
                o.kind = RS_SH_TEXT, o.x0 = p[0][0], o.y0 = p[0][1];
                std::snprintf(o.text, sizeof(o.text), "%s", s.text.c_str());
                keep = true;
                break;
            case K::gradient:
                if (p.size() < 2 || s.colours.size() != 4) break;
                o.kind = RS_SH_GRADIENT, o.x0 = p[0][0], o.y0 = p[0][1], o.x1 = p[1][0], o.y1 = p[1][1];
                std::memcpy(o.colours, s.colours.data(), sizeof(o.colours));
                keep = true;
                break;
            case K::game_image: keep = game_image_stand_in(s, o); break;
            default: break; // world shapes, pictures, the x-ray, meshes: not drawn by this overlay yet
            }
            n += keep;
        }
    return n;
}
