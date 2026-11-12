// SPDX-License-Identifier: GPL-3.0-or-later
#include "news.h"
#include "applog.h"
#include "config.h"
#include "gfx.h"
#include "net.h"
#include "theme.h"
#include "ui.h"
#include "util.h"
#include <atomic>
#include <mutex>
#include <thread>

namespace news {
static std::mutex g_m;
static Data g_d;
static std::atomic<bool> g_busy{false};

// "- a - b - c" (manifest.sh joins the commit subjects on one line) -> {a, b, c}.
static std::vector<std::string> split_notes(std::string s) {
    std::vector<std::string> out;
    if (s.compare(0, 2, "- ") == 0)
        s.erase(0, 2);
    for (size_t pos; (pos = s.find(" - ")) != std::string::npos; s.erase(0, pos + 3))
        out.push_back(s.substr(0, pos));
    if (!s.empty())
        out.push_back(s);
    return out;
}

void refresh() {
    if (g_busy.exchange(true))
        return;
    { std::lock_guard<std::mutex> l(g_m); g_d.busy = true; g_d.failed = false; }
    // ponytail: net::init is not thread-safe; a user job started in the first second could race it. Serialise if seen.
    std::thread([]() {
        Data d;
        std::string err, text;
        Cancel cancel{false};
        if (net::init(err) && net::get(UPDATE_MANIFEST_URL, &text, "", cancel, nullptr, err)) {
            d.version = util::kv(text, "version");
            d.date = util::kv(text, "date");
            d.game = util::kv(text, "game");
            d.announcement = util::kv(text, "announcement");
            d.announcement_link = util::kv(text, "announcement_link");
            d.launcher_version = util::kv(text, "launcher_version");
            d.launcher_pkg = util::kv(text, "launcher_pkg");
            d.notes = split_notes(util::kv(text, "notes"));
            d.loaded = !d.version.empty();
            if (!d.loaded)
                err = "updates.txt has no version";
        }
        d.failed = !d.loaded;
        d.error = err;
        applog::line("news: %s (version=%s notes=%d)", d.loaded ? "ok" : err.c_str(), d.version.c_str(), (int)d.notes.size());
        { std::lock_guard<std::mutex> l(g_m); g_d = d; }
        g_busy = false;
    }).detach();
}

Data get() {
    std::lock_guard<std::mutex> l(g_m);
    return g_d;
}

bool launcher_outdated(const Data &d) {
    return !d.launcher_version.empty() && d.launcher_version != LAUNCHER_VERSION;
}

void draw_banner(int x, int y, int w) {
    using namespace theme;
    Data d = get();
    ui::tile(x, y, w, 100, PANEL);
    gfx::rect(x, y, 6, 100, ACCENT);
    if (d.loaded) {
        gfx::text(gfx::body_font(), x + 24, y + 40, "Latest OrbiSkate plugin: " + d.version + (d.date.empty() ? "" : "  (" + d.date + ")"), TEXT, PANEL, w - 48);
        std::string line2 = !d.announcement.empty() ? d.announcement
                            : !d.notes.empty()      ? "Latest change: " + d.notes[0]
                                                    : "";
        if (launcher_outdated(d))
            line2 = "Launcher " + d.launcher_version + " is available (installed " LAUNCHER_VERSION ").";
        gfx::text(gfx::small_font(), x + 24, y + 80, line2, launcher_outdated(d) || !d.announcement.empty() ? WARN : DIM, PANEL, w - 48);
    } else {
        std::string m = d.busy ? "Checking the update channel..." : d.failed ? "News unavailable: " + d.error : "";
        gfx::text(gfx::body_font(), x + 24, y + 58, m, d.failed ? WARN : DIM, PANEL, w - 48);
    }
}
} // namespace news
