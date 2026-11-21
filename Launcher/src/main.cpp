// SPDX-License-Identifier: GPL-3.0-or-later
// OrbiSkate Launcher: PS4 homebrew front-end for skate. (CUSA37423) with the OrbiSkate plugin and Thunderstore mods.
// Modelled on the ReSkate PC launcher (Launcher/ of the ReSkate project); launch and install follow Itemzflow.
#include "config.h"
#include "downloads.h"
#include "gfx.h"
#include "home.h"
#include "mod_manager.h"
#include "mods.h"
#include "mods_panel.h"
#include "net.h"
#include "plugin.h"
#include "sys.h"
#include "ui.h"
#include "ime.h"
#include "util.h"
#include "applog.h"
#include "browse.h"
#include "info.h"
#include "news.h"
#include "settings.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <orbis/Pad.h>
#include <orbis/UserService.h>
#include <sstream>
#include <thread>

std::stringstream debugLogStream; // required by the toolchain's graphics.cpp

namespace {

// skate. launcher theme (see ui.h).
const Color BG = ui::BG, PANEL = ui::PANEL, ACCENT = ui::BLUE, TEXT = ui::TEXT, DIM = ui::MUTED;

// Pages. HOME is the tile menu; MOD MANAGER (T_MODS) leads to GET MODS (T_BROWSE) with R1; CIRCLE goes back.
enum Tab { T_HOME, T_MODS, T_BROWSE, T_SETTINGS, T_COUNT };

// ---- background job (network / install), one at a time; the UI draws its progress and can cancel it ----
struct Job {
    std::atomic<bool> running{false};
    Cancel cancel{false};
    std::mutex m;
    std::string title, msg;
    float frac = -1;
} job;

std::string g_toast;
int g_toast_frames = 0;
std::mutex g_toast_m;

void toast(const std::string &s) {
    std::lock_guard<std::mutex> l(g_toast_m);
    g_toast = s;
    g_toast_frames = 60 * 6;
}

template <class F> void start_job(const char *title, F fn) {
    if (job.running)
        return;
    if (downloads::busy()) { // the queue's thread writes the mods folder and mods.json
        toast("Wait for the mod downloads to finish (L3 shows them).");
        return;
    }
    job.running = true;
    job.cancel = false;
    {
        std::lock_guard<std::mutex> l(job.m);
        job.title = title;
        job.msg = "Please wait...";
        job.frac = -1;
    }
    std::thread([fn]() {
        Progress p = [](const std::string &msg, float frac) {
            std::lock_guard<std::mutex> l(job.m);
            job.msg = msg;
            job.frac = frac;
        };
        std::string result = fn(p, job.cancel);
        if (!result.empty())
            toast(result);
        job.running = false;
    }).detach();
}

// ---- state ----
struct State {
    int tab = T_HOME;
    int sel[T_COUNT] = {home::PLAY, 0, 0, 0}; // a controller starts on PLAY
    std::string user;
    bool game = false, plugin_ok = false, plugin_declared = false;
    std::string boot_error;
    std::vector<mods::Installed> installed;
    std::vector<mods::Package> listing; // guarded by job exclusivity: written by a job, read when it is not running
    bool listing_loaded = false;
    int updates = 0; // installed mods the listing has a newer version of
    bool verify_tls = false; // no CA bundle on the console: verification is opt-in
} S;

void refresh() {
    S.game = sys::app_installed(GAME_TITLE_ID);
    S.plugin_ok = plugin::installed();
    S.plugin_declared = plugin::declared();
    S.installed = mods::installed();
    S.updates = 0;
    if (S.listing_loaded && !job.running)
        for (auto &i : S.installed) {
            mod_manager::Mod m;
            m.folder = i.folder;
            m.version = i.version;
            S.updates += mod_manager::update_for(m, S.listing) != nullptr;
        }
    mods_panel::refresh();
}

void load_settings() {
    std::string t;
    if (util::read_file(SETTINGS_FILE, t))
        S.verify_tls = util::kv(t, "verify_tls") == "1";
    net::set_verify_tls(S.verify_tls);
}

void save_settings() {
    util::mkdirs(DATA_DIR);
    util::write_file(SETTINGS_FILE, std::string("verify_tls=") + (S.verify_tls ? "1" : "0") + "\n");
    net::set_verify_tls(S.verify_tls);
}

std::string game_pkg_url() {
    std::string url;
    if (util::read_file(GAME_PKG_URL_FILE, url)) {
        while (!url.empty() && (url.back() == '\n' || url.back() == '\r' || url.back() == ' '))
            url.pop_back();
        if (!url.empty())
            return url;
    }
    return GAME_PKG_URL;
}

// ---- actions ----
// Plugin present (downloaded from the release channel if not) and declared in plugins.ini.
bool prepare_plugin(const Progress &p, const Cancel &c, std::string &err) {
    if (!plugin::installed()) {
        std::string version;
        if (!net::init(err) || !plugin::update(p, c, err, version))
            return false;
    }
    return plugin::ensure_declared(err);
}

void do_play() {
    start_job("Launching skate.", [](const Progress &p, const Cancel &c) -> std::string {
        std::string err;
        if (!prepare_plugin(p, c, err))
            return "OrbiSkate plugin: " + err;
        p("Starting the game", -1.0f);
        if (!sys::launch(GAME_TITLE_ID, err))
            return err;
        sceKernelSleep(2);
        sys::quit();
        return "";
    });
}

void do_install_game() {
    std::string url = game_pkg_url();
    if (url.empty()) {
        toast("No game package URL: put it in " GAME_PKG_URL_FILE);
        return;
    }
    start_job("Installing skate.", [url](const Progress &p, const Cancel &c) -> std::string {
        // BGFT downloads and installs at once from the URL (Remote PKG Installer); we only read the PKG header first.
        std::string err, hdr;
        applog::line("install: url=%s", url.c_str());
        if (!net::init(err) || !net::get(url, &hdr, "", c, nullptr, err, "bytes=0-4095")) {
            applog::line("install: header: %s", err.c_str());
            return "Cannot read the package header: " + err;
        }
        if (!sys::install_pkg(url, hdr, GAME_TITLE_ID, p, c, err))
            return err;
        if (!prepare_plugin(p, c, err))
            return "Game installed, but the OrbiSkate plugin failed: " + err;
        return "Game and OrbiSkate plugin installed.";
    });
}

void do_update_plugin() {
    start_job("OrbiSkate plugin", [](const Progress &p, const Cancel &c) -> std::string {
        std::string err, version;
        if (!net::init(err) || !plugin::update(p, c, err, version))
            return err;
        return "Plugin " + version + " is installed. Start the game to use it.";
    });
}

void draw_job() {
    ui::scrim(200);
    std::string title, msg;
    float frac;
    {
        std::lock_guard<std::mutex> l(job.m);
        title = job.title;
        msg = job.msg;
        frac = job.frac;
    }
    gfx::fill(460, 380, 1000, 320, PANEL, 245);
    gfx::rect(460, 380, 5, 320, ACCENT);
    gfx::text(gfx::tile_font(), 500, 450, title, TEXT, PANEL, 920);
    gfx::text(gfx::body_font(), 500, 520, msg, DIM, PANEL, 920);
    ui::progress_bar(500, 570, 920, 24, frac);
    ui::hint_text(gfx::small_font(), 500, 660, "CIRCLE: cancel", DIM, PANEL);
}

home::Info home_info() {
    home::Info hi;
    hi.game = S.game;
    hi.plugin_ok = S.plugin_ok;
    hi.plugin_declared = S.plugin_declared;
    hi.mods_total = (int)S.installed.size();
    for (auto &i : S.installed)
        hi.mods_on += i.enabled;
    hi.updates = S.updates;
    hi.user = S.user;
    hi.boot_error = S.boot_error;
    hi.busy = job.running;
    if (hi.busy) {
        std::lock_guard<std::mutex> l(job.m);
        hi.job_title = job.title;
        hi.job_msg = job.msg;
        hi.job_frac = job.frac;
    }
    return hi;
}

// The home screen shows a running job in its own tiles; every other page gets the overlay.
bool home_shown() { return S.tab == T_HOME && !info::active(); }

void draw_frame() {
    const bool sub = !home_shown();
    gfx::begin(BG, sub);
    if (info::active()) {
        info::draw();
    } else {
        switch (S.tab) {
        case T_HOME: home::draw(S.sel[T_HOME], home_info()); break;
        case T_MODS:
        case T_BROWSE: {
            ui::Page p = ui::page("MOD MANAGER", ui::S(282));
            p.foot_y -= downloads::bar_height();
            mods_panel::tiles(p, S.tab == T_BROWSE ? 1 : mods_panel::page());
            if (S.tab == T_MODS) mods_panel::draw(p);
            else browse::draw(p);
            downloads::draw(p);
            break;
        }
        case T_SETTINGS: settings::draw(S.verify_tls, S.plugin_ok); break;
        }
        ui::hint_bar(S.tab == T_HOME     ? (job.running ? "CIRCLE  Cancel" : "D-PAD  Move      CROSS  Select      TRIANGLE  Refresh")
                     : downloads::open() && (S.tab == T_MODS || S.tab == T_BROWSE) ? downloads::hint()
                     : S.tab == T_MODS   ? mods_panel::hint()
                     : S.tab == T_BROWSE ? browse::hint()
                                         : settings::hint());
    }
    {
        std::lock_guard<std::mutex> l(g_toast_m);
        if (g_toast_frames > 0) {
            g_toast_frames--;
            ui::tile(80, 930, 1760, 56, PANEL);
            gfx::rect(80, 930, 5, 56, ACCENT);
            gfx::text(gfx::body_font(), 104, 969, g_toast, TEXT, PANEL, 1710);
        }
    }
    if (job.running && !home_shown())
        draw_job();
    ui::draw_modal();
    gfx::present();
}

// ---- input ----
void go(int tab) {
    S.tab = tab;
    refresh();
    if (tab == T_BROWSE)
        browse::enter();
}

// The MOD MANAGER's page tiles: 0 MY MODS, 1 GET MODS, 2 PROFILES.
void go_page(int page) {
    if (page == 1) {
        go(T_BROWSE);
        return;
    }
    go(T_MODS);
    mods_panel::show(page);
}

void activate_home() {
    switch (S.sel[T_HOME]) {
    case home::SETTINGS: go(T_SETTINGS); break;
    case home::MODS: go(T_MODS); break; // the game loads none until the plugin merges them (phase 2)
    case home::PLAY: S.game ? do_play() : do_install_game(); break;
    default: info::open(home::opens(S.sel[T_HOME], home_info())); break;
    }
}

void on_button(unsigned b) {
    if (ui::modal_button(b))
        return;
    if (job.running) { // CANCEL on the home screen's PLAY tile, CIRCLE anywhere
        if ((b & ORBIS_PAD_BUTTON_CIRCLE) || (home_shown() && S.sel[T_HOME] == home::PLAY && (b & ORBIS_PAD_BUTTON_CROSS)))
            job.cancel = true;
        return;
    }
    if (info::active()) {
        info::on_button(b);
        return;
    }
    switch (S.tab) {
    case T_MODS:   // MY MODS and PROFILES: src/mods_panel.cpp
    case T_BROWSE: { // GET MODS: src/browse.cpp (its CIRCLE first clears a search, then leaves)
        if (downloads::open() || (b & ORBIS_PAD_BUTTON_L3)) {
            downloads::on_button(b);
            return;
        }
        const bool mods = S.tab == T_MODS;
        const int shown = mods ? mods_panel::page() : 1;
        if ((mods ? mods_panel::at_root() : browse::can_leave()) && (b & ORBIS_PAD_BUTTON_CIRCLE)) go(T_HOME);
        else if ((mods ? mods_panel::at_root() : !browse::modal()) && (b & (ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1)))
            go_page((shown + ((b & ORBIS_PAD_BUTTON_R1) ? 1 : 2)) % 3);
        else if (mods) mods_panel::on_button(b);
        else browse::on_button(b);
        return;
    }
    case T_SETTINGS: {
        if (b & ORBIS_PAD_BUTTON_CIRCLE) { go(T_HOME); return; }
        bool before = S.verify_tls;
        if (settings::on_button(b, S.verify_tls) == settings::UPDATE_PLUGIN)
            do_update_plugin();
        if (before != S.verify_tls)
            save_settings();
        return;
    }
    default: break;
    }
    int &sel = S.sel[S.tab];
    if (S.tab == T_HOME) {
        sel = home::move(sel, b, home_info());
        if (b & ORBIS_PAD_BUTTON_CROSS) activate_home();
        if (b & ORBIS_PAD_BUTTON_TRIANGLE) { // refresh: rescan the console and re-read the update channel
            refresh();
            news::refresh();
        }
        return;
    }
}

} // namespace

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (!gfx::init("/app0/assets/fonts"))
        for (;;)
            sceKernelSleep(1);

    OrbisUserServiceInitializeParams up;
    up.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST;
    sceUserServiceInitialize(&up);
    int32_t user = 0;
    sceUserServiceGetInitialUser(&user);
    scePadInit();
    int pad = scePadOpen(user, 0, 0, nullptr);
    char uname[32] = {0};
    if (sceUserServiceGetUserName(user, uname, sizeof uname) == 0)
        S.user = uname;
    home::init();

    util::mkdirs(MODS_DIR);
    applog::init();
    load_settings();
    settings::load();
    news::refresh();
    mods_panel::init({[](const std::string &m) { toast(m); }, [](const char *t, mods_panel::JobFn fn) { start_job(t, fn); },
                      &S.listing, &S.listing_loaded});
    sys::init(S.boot_error);
    home::load_avatar(user);
    refresh();

    ui::load();
    browse::init({[](const char *t, browse::JobFn fn) { start_job(t, fn); }, [](const std::string &m) { toast(m); },
                  []() { return job.running.load(); }});
    ime::set_idle(draw_frame); // keeps the screen flipping while the system keyboard is open
    bool was_running = false;
    for (;;) {
        if (was_running && !job.running) // a job may have installed the game, the plugin or mods: rescan
            refresh();
        was_running = job.running;
        if (downloads::collect()) { // mods arrived: MY MODS and GET MODS have them while the rest come in
            S.installed = mods::installed();
            mods_panel::rescan_later();
            browse::installed_changed();
        }
        unsigned pressed = ui::poll_pad(pad); // D-pad + left stick, with repeat
        if (pressed)
            on_button(pressed);
        draw_frame();
    }
}
