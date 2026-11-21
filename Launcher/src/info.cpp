// SPDX-License-Identifier: GPL-3.0-or-later
#include "info.h"
#include "applog.h"
#include "config.h"
#include "gfx.h"
#include "news.h"
#include "theme.h"
#include "ui.h"
#include <algorithm>
#include <orbis/Pad.h>
#include <string>
#include <vector>

namespace info {
namespace {
using namespace theme;
Screen g_screen = NONE;
int g_scroll = 0;

const char *kLegal =
    "OrbiSkate is a fan project. It is not affiliated with, endorsed or sponsored by Electronic Arts or Full Circle. "
    "skate. and all related names belong to their owners.\n"
    "\n"
    "LICENSE\n"
    "OrbiSkate (plugin and launcher) is free software under the GNU General Public License v3.0 or later, derived from "
    "ReSkate. It comes with no warranty. The source is at git.lbxmb.fr/interverti/orbiskate.\n"
    "\n"
    "GAME FILES\n"
    "The launcher downloads and installs a skate. game package hosted by the OrbiSkate project (files.lbxmb.fr). skate. "
    "belongs to Electronic Arts; this package is shared by fans, without EA's permission. You need a jailbroken console "
    "running GoldHEN. "
    "Use it at your own risk: modifying a console or a game may break its terms of service and can cause crashes or "
    "data loss.\n"
    "\n"
    "PRIVACY\n"
    "The plugin never contacts EA or PSN servers. The launcher only reads the OrbiSkate update channel and asset "
    "repository (git.lbxmb.fr), Thunderstore (thunderstore.io, for mods) and the game package host (files.lbxmb.fr, or the "
    "URL you configure). It sends the HTTP User-Agent " USER_AGENT " and your console's IP address is visible to those hosts. "
    "Nothing else is collected. Profile and progress stay on the console in /data/OrbiSkate/. The launcher log is "
    "/data/OrbiSkate/launcher.log.\n"
    "\n"
    "ONLINE\n"
    "Online features, when you use them, are handled by the OrbiSkate backend: an account name and a password hash "
    "(argon2id), your session activity and, during a session, game traffic relayed by the server. See the account page.";

const char *kAccount =
    "Sign-in is not done from the launcher.\n"
    "\n"
    "The OrbiSkate backend (accounts, sessions, UDP relay) exists, but the console pairs with it from inside the game "
    "(plugin option online_pair_on_boot, device code approved on the backend's web page). The launcher has no "
    "login form and no backend address of its own yet, so there is nothing to sign in to here.";

std::vector<std::string> wrap(const std::string &text, gfx::Font &f, int w) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t e = text.find('\n', pos);
        if (e == std::string::npos) e = text.size();
        std::string para = text.substr(pos, e - pos), cur;
        size_t p = 0;
        if (para.empty()) out.push_back("");
        while (p < para.size()) {
            size_t sp = para.find(' ', p);
            if (sp == std::string::npos) sp = para.size();
            std::string word = para.substr(p, sp - p), next = cur.empty() ? word : cur + " " + word;
            if (!cur.empty() && gfx::text_width(f, next) > w) {
                out.push_back(cur);
                cur = word;
            } else
                cur = next;
            p = sp + 1;
        }
        if (!cur.empty()) out.push_back(cur);
        pos = e + 1;
    }
    return out;
}

std::string content(const char *&title) {
    news::Data d = news::get();
    switch (g_screen) {
    case LEGAL: title = "LEGAL"; return kLegal;
    case ACCOUNT: title = "ACCOUNT"; return kAccount;
    case NEWS:
        title = "NEWS";
        return d.announcement + (d.announcement_link.empty() ? "" : "\n\n" + d.announcement_link);
    case ABOUT: {
        title = "ABOUT";
        std::string s = "OrbiSkate Launcher " LAUNCHER_VERSION "\nGPL-3.0-or-later. Launch and install follow Itemzflow.\n\n";
        if (d.loaded)
            s += "Update channel: plugin " + d.version + (d.date.empty() ? "" : " (" + d.date + ")") + "\n";
        if (news::launcher_outdated(d))
            s += "\nA new launcher is announced: " + d.launcher_version +
                 (d.launcher_pkg.empty() ? "" : "\nPackage: " + d.launcher_pkg) +
                 "\nInstall it over this one from the PKG (the launcher cannot replace itself yet).\n";
        else if (d.loaded)
            s += "Launcher: no newer version announced.\n";
        s += "\nLog: " DATA_DIR "/launcher.log";
        return s;
    }
    default: {
        title = "CHANGELOG";
        if (!d.loaded)
            return d.busy ? "Loading..." : "Could not load the update channel: " + d.error + "\n\nTRIANGLE: try again";
        std::string s = "OrbiSkate plugin " + d.version + (d.date.empty() ? "" : "  -  " + d.date) + "\n\n";
        for (auto &n : d.notes) s += "- " + n + "\n";
        if (d.notes.empty()) s += "No notes in this release.";
        return s;
    }
    }
}
} // namespace

void open(Screen s) {
    g_screen = s;
    g_scroll = 0;
    if (s == CHANGELOG && !news::get().loaded) news::refresh();
    applog::line("screen %d", (int)s);
}
bool active() { return g_screen != NONE; }

void draw() {
    if (g_screen == NONE) return;
    const char *title = "";
    std::string text = content(title);
    ui::page_header(title); // the frame already holds the dimmed background (main.cpp)
    ui::tile(70, 150, 1780, 840, PANEL);
    auto lines = wrap(text, gfx::body_font(), 1700);
    const int lh = 40, visible = 20;
    int maxs = std::max(0, (int)lines.size() - visible);
    g_scroll = std::max(0, std::min(g_scroll, maxs));
    for (int i = 0; i < visible && g_scroll + i < (int)lines.size(); i++)
        gfx::text(gfx::body_font(), 100, 205 + i * lh, lines[g_scroll + i], TEXT, PANEL);
    if (maxs > 0)
        gfx::text(gfx::small_font(), 1740, 975, std::to_string(g_scroll + 1) + "/" + std::to_string(maxs + 1), DIM, BG);
    ui::hint_bar(g_screen == CHANGELOG ? "UP/DOWN: scroll   TRIANGLE: reload   CIRCLE: back" : "UP/DOWN: scroll   CIRCLE: back");
}

void on_button(unsigned b) {
    if (b & ORBIS_PAD_BUTTON_CIRCLE) g_screen = NONE;
    if (b & ORBIS_PAD_BUTTON_UP) g_scroll--;
    if (b & ORBIS_PAD_BUTTON_DOWN) g_scroll++;
    if (b & ORBIS_PAD_BUTTON_L1) g_scroll -= 10;
    if (b & ORBIS_PAD_BUTTON_R1) g_scroll += 10;
    if (b & ORBIS_PAD_BUTTON_TRIANGLE && g_screen == CHANGELOG) news::refresh();
}
} // namespace info
