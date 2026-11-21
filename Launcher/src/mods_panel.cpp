// SPDX-License-Identifier: GPL-3.0-or-later
#include "mods_panel.h"
#include "browse.h"
#include "downloads.h"
#include "ui.h"
#include "config.h"
#include "gfx.h"
#include "ime.h"
#include "mod_manager.h"
#include "net.h"
#include "profiles.h"
#include "theme.h"
#include "util.h"

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <orbis/Pad.h>
#include <stdio.h>

namespace mods_panel {

using namespace theme;
using mod_manager::Mod;

namespace {

enum View { V_LIST, V_DETAILS, V_PROFILES };

struct Line {
    std::string text;
    Color color;
    bool big;
};

struct Modal {
    bool open = false;
    std::string title, cross, square;
    std::vector<std::string> lines;
    std::function<void()> on_cross, on_square;
};

Env E;
View g_view = V_LIST;
std::vector<Mod> g_mods;
std::vector<std::string> g_upd; // per mod: newer version on Thunderstore, "" = none
int g_sel = 0;
mod_manager::Conflicts g_conf;
bool g_seen_loaded = false;
std::atomic<bool> g_dirty{false};

std::string g_det_folder;
std::vector<Line> g_det;
int g_det_scroll = 0;

profiles::Store g_store;
std::vector<char> g_in_use; // per profile
int g_psel = 0;

Modal g_modal;

std::mutex g_pm;
std::vector<std::function<void()>> g_pending; // run on the UI thread by draw()

// Runs on the UI thread at the next frame (jobs run on another thread and must not touch the panel's state).
void post_ui(std::function<void()> f) {
    std::lock_guard<std::mutex> l(g_pm);
    g_pending.push_back(std::move(f));
}

void toast(const std::string &s) {
    if (E.toast)
        E.toast(s);
}

std::string join(const std::vector<std::string> &v) {
    std::string o;
    for (auto &s : v)
        o += (o.empty() ? "" : ", ") + s;
    return o;
}

std::vector<std::string> wrap(const std::string &text, int width) {
    std::vector<std::string> out;
    std::string cur;
    size_t i = 0;
    while (i < text.size()) {
        size_t sp = text.find(' ', i);
        std::string w = text.substr(i, sp == std::string::npos ? std::string::npos : sp - i);
        i = sp == std::string::npos ? text.size() : sp + 1;
        std::string next = cur.empty() ? w : cur + " " + w;
        if (!cur.empty() && gfx::text_width(gfx::small_font(), next) > width) {
            out.push_back(cur);
            cur = w;
        } else {
            cur = next;
        }
    }
    if (!cur.empty())
        out.push_back(cur);
    return out;
}

int index_of(const std::string &folder) {
    for (size_t i = 0; i < g_mods.size(); i++)
        if (g_mods[i].folder == folder)
            return (int)i;
    return -1;
}

std::vector<profiles::ProfileMod> as_profile_mods() {
    std::vector<profiles::ProfileMod> v;
    for (auto &m : g_mods) {
        unsigned a, b, c;
        char t;
        bool ok = sscanf(m.version.c_str(), "%u.%u.%u%c", &a, &b, &c, &t) == 3;
        v.push_back({m.folder, ok ? m.version : "0.0.0", m.enabled});
    }
    return v;
}

void recompute_in_use() {
    auto cur = as_profile_mods();
    g_in_use.clear();
    for (auto &p : g_store.list)
        g_in_use.push_back(profiles::in_use(p, cur, g_store.keep_others));
}

void recompute_updates() {
    g_upd.assign(g_mods.size(), "");
    g_seen_loaded = E.listing_loaded && *E.listing_loaded;
    if (!g_seen_loaded)
        return;
    for (size_t i = 0; i < g_mods.size(); i++)
        if (auto *p = mod_manager::update_for(g_mods[i], *E.listing))
            g_upd[i] = p->version;
}

void rescan(bool conflicts = true) {
    g_mods = mod_manager::scan();
    g_sel = std::max(0, std::min(g_sel, (int)g_mods.size() - 1));
    recompute_updates();
    recompute_in_use();
    if (conflicts)
        mod_manager::scan_conflicts(g_mods);
    g_conf = mod_manager::Conflicts();
}

bool ensure_listing(const Cancel &c, std::string &err) {
    if (E.listing_loaded && *E.listing_loaded)
        return true;
    if (!net::init(err) || !mods::fetch_listing(*E.listing, c, err))
        return false;
    *E.listing_loaded = true;
    return true;
}

void open_modal(const std::string &title, std::vector<std::string> lines, const std::string &cross = "", std::function<void()> on_cross = nullptr,
                const std::string &square = "", std::function<void()> on_square = nullptr) {
    g_modal = {true, title, cross, square, std::move(lines), std::move(on_cross), std::move(on_square)};
}

// ---- mod actions ----
void do_update(std::vector<std::string> folders) {
    if (E.listing_loaded && *E.listing_loaded) { // the downloads queue, as GET MODS does (start_store_install)
        std::vector<mods::Package> pk;
        for (auto &f : folders)
            if (const mods::Package *p = mod_manager::find_package(f, *E.listing))
                pk.push_back(*p);
        std::string err = downloads::add(pk, *E.listing);
        if (!err.empty() && E.toast)
            E.toast(err);
        return;
    }
    if (!E.start_job)
        return;
    E.start_job("Updating mods", [folders](const Progress &p, const Cancel &c) -> std::string {
        std::string err;
        if (!ensure_listing(c, err))
            return err;
        int done = 0;
        std::vector<std::string> failed;
        for (auto &f : folders) {
            const mods::Package *pkg = mod_manager::find_package(f, *E.listing);
            if (!pkg) {
                failed.push_back(f + " (not on Thunderstore)");
                continue;
            }
            if (!mod_manager::install(*pkg, *E.listing, p, c, err)) {
                failed.push_back(f + " (" + err + ")");
                if (c)
                    break;
                continue;
            }
            done++;
        }
        g_dirty = true;
        std::string r = std::to_string(done) + " mod(s) updated.";
        return failed.empty() ? r : r + " Failed: " + join(failed);
    });
}

void update_all() {
    std::vector<std::string> f;
    for (size_t i = 0; i < g_mods.size(); i++)
        if (!g_upd[i].empty())
            f.push_back(g_mods[i].folder);
    if (f.empty() && !g_seen_loaded) { // never checked: fetch the list, then update what is outdated
        E.start_job("Updating mods", [](const Progress &p, const Cancel &c) -> std::string {
            std::string err;
            p("Fetching the mod list", -1.0f);
            if (!ensure_listing(c, err))
                return err;
            int done = 0;
            for (auto &m : mod_manager::scan())
                if (auto *pkg = mod_manager::update_for(m, *E.listing)) {
                    if (c || !mod_manager::install(*pkg, *E.listing, p, c, err))
                        break;
                    done++;
                }
            g_dirty = true;
            return done ? std::to_string(done) + " mod(s) updated." : (err.empty() ? "All mods are up to date." : err);
        });
        return;
    }
    if (f.empty())
        toast("All mods are up to date.");
    else
        do_update(f);
}

void ask_remove(const std::string &folder) {
    std::vector<std::string> target{folder};
    auto orphans = mod_manager::orphaned_dependencies(target, g_mods);
    auto needed = mod_manager::dependents(folder, g_mods);
    std::vector<std::string> lines{folder};
    if (!needed.empty())
        lines.push_back("Still needed by: " + join(needed));
    if (!orphans.empty())
        lines.push_back("Brought in by it and used by nothing else: " + join(orphans));
    auto go = [](std::vector<std::string> list) {
        return [list]() {
            bool ok = mod_manager::remove_all(list);
            toast(ok ? std::to_string(list.size()) + " mod(s) removed." : "Some files could not be removed.");
            g_view = V_LIST;
            rescan();
        };
    };
    std::vector<std::string> all = target;
    all.insert(all.end(), orphans.begin(), orphans.end());
    if (orphans.empty())
        open_modal("Remove this mod?", lines, "Remove", go(target));
    else
        open_modal("Remove this mod?", lines, "Remove with unused dependencies", go(all), "Remove only this mod", go(target));
}

void toggle(int i) {
    if (i < 0 || i >= (int)g_mods.size())
        return;
    mods::set_enabled(g_mods[i].folder, !g_mods[i].enabled);
    std::string f = g_mods[i].folder;
    rescan();
    g_sel = std::max(0, index_of(f));
}

void move_mod(int delta) {
    int j = g_sel + delta;
    if (g_sel < 0 || g_sel >= (int)g_mods.size() || j < 0 || j >= (int)g_mods.size())
        return;
    std::swap(g_mods[g_sel], g_mods[j]);
    g_sel = j;
    mod_manager::save_order(g_mods);
    recompute_updates();
    recompute_in_use();
    mod_manager::scan_conflicts(g_mods);
    g_conf = mod_manager::Conflicts();
}

// ---- details ----
void open_details(const std::string &folder) {
    int idx = index_of(folder);
    if (idx < 0) {
        g_view = V_LIST;
        return;
    }
    const Mod &m = g_mods[idx];
    g_det.clear();
    g_det_scroll = 0;
    g_det_folder = folder;
    auto add = [&](const std::string &t, Color c = DIM, bool big = false) { g_det.push_back({t, c, big}); };
    auto para = [&](const std::string &t, Color c = DIM) {
        for (auto &l : wrap(t, 1700))
            add(l, c);
    };
    add(m.title, TEXT, true);
    std::string owner = mod_manager::owner_of(folder);
    add(folder + (m.version.empty() ? "" : "   v" + m.version) + (owner.empty() ? "" : "   by " + owner) + "   " +
            (m.enabled ? "ENABLED" : "DISABLED") + "   load order " + std::to_string(idx + 1) + "/" + std::to_string(g_mods.size()),
        m.enabled ? OK : DIM);
    bool capped = false;
    unsigned long long sz = mod_manager::folder_size(folder, &capped);
    add("Size on disk: " + util::human_size(sz) + (capped ? " (at least)" : ""));
    if (!m.description.empty())
        para(m.description, TEXT);
    add("");
    if (!g_upd[idx].empty())
        add("Update available: v" + m.version + " -> v" + g_upd[idx] + "   (TRIANGLE: update)", WARN);
    else if (g_seen_loaded)
        add(mod_manager::find_package(folder, *E.listing) ? "Up to date." : "Not on the Thunderstore list.", OK);
    else
        add("Update status unknown: open GET MODS (or press TOUCHPAD) to check Thunderstore.");
    if (!m.deps.empty()) {
        add("Dependencies", ACCENT);
        bool missing = false;
        for (auto &d : m.deps) {
            int k = index_of(d);
            if (k < 0)
                missing = true;
            add("  " + d + (k >= 0 ? "   installed v" + g_mods[k].version : "   MISSING"), k >= 0 ? DIM : BAD);
        }
        if (missing)
            add("  TRIANGLE reinstalls this mod with its missing dependencies.", WARN);
    }
    auto bi = mod_manager::brought_in(folder);
    if (!bi.empty()) {
        add("Mod pack: brought in " + std::to_string(bi.size()) + " mod(s) with its install", ACCENT);
        para("  " + join(bi));
    }
    auto needed = mod_manager::dependents(folder, g_mods);
    if (!needed.empty())
        para("Needed by: " + join(needed), WARN);
    g_conf = mod_manager::conflicts();
    if (!g_conf.done) {
        add("Conflicts: still checking files...");
    } else {
        auto lt = g_conf.loses_to.find(folder);
        auto bt = g_conf.beats.find(folder);
        if (lt != g_conf.loses_to.end())
            for (auto &kv : lt->second)
                add("Conflict: " + std::to_string(kv.second) + " file(s) overridden by " + kv.first + " (higher in load order)", WARN);
        if (bt != g_conf.beats.end())
            for (auto &kv : bt->second)
                add("Overrides " + kv.first + " on " + std::to_string(kv.second) + " file(s)", DIM);
        if (lt == g_conf.loses_to.end() && bt == g_conf.beats.end())
            add("No file conflicts with other enabled mods.", OK);
    }
    auto rd = mod_manager::readme_lines(folder, 1700, 400);
    if (!rd.empty()) {
        add("");
        add("README", ACCENT);
        for (auto &l : rd)
            add(l, DIM);
    }
    g_view = V_DETAILS;
}

// ---- profiles ----
void save_store() {
    if (!profiles::save(g_store))
        toast("Could not write profiles.json.");
    recompute_in_use();
}

void add_profile(profiles::Profile p, const char *verb) {
    if (g_store.list.size() >= profiles::kMaxProfiles) {
        toast("Too many profiles (max " + std::to_string(profiles::kMaxProfiles) + ").");
        return;
    }
    p.name = g_store.free_name(profiles::clean_name(p.name));
    g_store.active = p.name;
    std::string n = p.name;
    g_store.list.push_back(std::move(p));
    g_psel = (int)g_store.list.size() - 1;
    save_store();
    toast(std::string(verb) + " \"" + n + "\".");
}

profiles::Profile capture(const std::string &name) {
    profiles::Profile p;
    p.name = name;
    p.mods = as_profile_mods();
    if (p.mods.size() > profiles::kMaxMods)
        p.mods.resize(profiles::kMaxMods);
    return p;
}

std::string load_job(profiles::Profile p, bool keep, const Progress &pr, const Cancel &c) {
    auto to_pm = [](const std::vector<Mod> &v) {
        std::vector<profiles::ProfileMod> r;
        for (auto &m : v)
            r.push_back({m.folder, m.version, m.enabled});
        return r;
    };
    auto a = profiles::apply(p, to_pm(mod_manager::scan()), keep);
    std::vector<std::string> unobtainable;
    std::string err;
    if (!a.missing.empty()) {
        if (!ensure_listing(c, err))
            return "Missing mods need the Thunderstore list: " + err;
        for (auto &m : a.missing) {
            const mods::Package *pkg = mod_manager::find_package(m.name, *E.listing);
            if (!pkg)
                unobtainable.push_back(m.name);
            else if (!mod_manager::install(*pkg, *E.listing, pr, c, err))
                return err; // cancelled or failed: nothing switched yet
        }
        a = profiles::apply(p, to_pm(mod_manager::scan()), keep);
    }
    auto have = mod_manager::scan();
    std::vector<Mod> ordered;
    for (auto &e : a.order)
        for (auto &m : have)
            if (m.folder == e.name) {
                m.enabled = e.enabled; // save_order writes it
                ordered.push_back(m);
                break;
            }
    mod_manager::save_order(ordered);
    std::string name = p.name;
    post_ui([name]() {
        g_store.active = name;
        save_store();
        g_dirty = true;
    });
    std::string r = "Profile \"" + name + "\" loaded.";
    if (!unobtainable.empty())
        r += " Not on Thunderstore: " + join(unobtainable);
    return r;
}

void load_profile(int i) {
    if (i < 0 || i >= (int)g_store.list.size() || !E.start_job)
        return;
    profiles::Profile p = g_store.list[i];
    bool keep = g_store.keep_others;
    E.start_job("Loading profile", [p, keep](const Progress &pr, const Cancel &c) { return load_job(p, keep, pr, c); });
}

void export_code(int i) {
    if (i < 0 || i >= (int)g_store.list.size() || !E.start_job)
        return;
    std::string payload = profiles::code_payload(g_store.list[i]), name = g_store.list[i].name;
    E.start_job("Creating profile code", [payload, name](const Progress &p, const Cancel &c) -> std::string {
        std::string err, reply, code;
        p("Sending the profile to Thunderstore", -1.0f);
        if (!net::init(err) || !net::post(profiles::create_url(), payload, reply, c, err))
            return "Could not create the code: " + err;
        if (!profiles::parse_created_code(reply, code, err))
            return err;
        post_ui([name, code]() {
            open_modal("Profile code for \"" + name + "\"", {code, "", "Import it in r2modman, ReSkate or here (PROFILES > IMPORT FROM CODE)."}, "OK");
        });
        return "";
    });
}

void import_code() {
    std::string text;
    if (!ime::prompt("Profile code", "", text, 64))
        return;
    while (!text.empty() && text.back() == ' ')
        text.pop_back();
    while (!text.empty() && text[0] == ' ')
        text.erase(text.begin());
    if (!profiles::valid_code(text)) {
        toast("That is not a profile code (hex digits and dashes).");
        return;
    }
    E.start_job("Importing profile", [text](const Progress &p, const Cancel &c) -> std::string {
        std::string err, body;
        profiles::Profile prof;
        p("Fetching the profile", -1.0f);
        if (!net::init(err) || !net::get(profiles::get_url(text), &body, "", c, nullptr, err))
            return "Could not fetch the profile: " + err;
        if (!profiles::parse_code_payload(body, prof, err))
            return err;
        post_ui([prof]() {
            add_profile(prof, "Imported");
            g_view = V_PROFILES;
        });
        return "";
    });
}

void save_current() {
    std::string name;
    if (!ime::prompt("Profile name", g_store.free_name("Profile"), name, (int)profiles::kMaxName))
        return;
    name = profiles::clean_name(name);
    if (g_store.find(name))
        name = g_store.free_name(name);
    add_profile(capture(name), "Saved");
}

void rename_profile(int i) {
    if (i < 0 || i >= (int)g_store.list.size())
        return;
    std::string old = g_store.list[i].name, name;
    if (!ime::prompt("Rename profile", old, name, (int)profiles::kMaxName))
        return;
    name = profiles::clean_name(name);
    if (g_store.find(name) && g_store.find(name) != &g_store.list[i]) {
        toast("A profile with that name exists.");
        return;
    }
    if (g_store.active == old)
        g_store.active = name;
    g_store.list[i].name = name;
    save_store();
}

void ask_delete_profile(int i) {
    if (i < 0 || i >= (int)g_store.list.size())
        return;
    std::string n = g_store.list[i].name;
    open_modal("Delete profile?", {n, "The mods themselves stay installed."}, "Delete", [n]() {
        for (size_t k = 0; k < g_store.list.size(); k++)
            if (g_store.list[k].name == n) {
                g_store.list.erase(g_store.list.begin() + k);
                break;
            }
        if (g_store.active == n)
            g_store.active.clear();
        g_psel = std::max(0, std::min(g_psel, (int)g_store.list.size() + 2));
        save_store();
    });
}

void ask_overwrite_profile(int i) {
    if (i < 0 || i >= (int)g_store.list.size())
        return;
    std::string n = g_store.list[i].name;
    open_modal("Replace this profile with the mods installed now?", {n}, "Replace", [n]() {
        if (auto *p = g_store.find(n)) {
            *p = capture(n);
            save_store();
            toast("Profile \"" + n + "\" updated.");
        }
    });
}

constexpr int kProfileActions = 3; // save current, import, keep-others switch

void profiles_activate() {
    switch (g_psel) {
    case 0: save_current(); break;
    case 1: import_code(); break;
    case 2:
        g_store.keep_others = !g_store.keep_others;
        save_store();
        break;
    default: load_profile(g_psel - kProfileActions); break;
    }
}

// ---- MY MODS: what it shows (reference gui_mods.cpp installed_page) ----
using ui::S;

// The kinds, one shown at a time (filter_all / filter_data / filter_maps / filter_plugins).
enum Kind { K_ALL, K_DATA, K_MAPS, K_PLUGINS, K_COUNT };
const char *const kKindNames[K_COUNT] = {"All", "Game data", "Maps", "Plugins"};
int g_kind = K_ALL;

bool shows(const Mod &m, int kind) {
    switch (kind) {
    case K_DATA: return !m.levels && m.layout;
    case K_MAPS: return m.levels;
    case K_PLUGINS: return m.plugin;
    default: return true;
    }
}

int kind_count(int kind) {
    int n = 0;
    for (auto &m : g_mods)
        n += shows(m, kind);
    return n;
}

// A kind no mod is of is not offered, unless it is the one showing.
std::vector<int> kinds_offered() {
    std::vector<int> v;
    for (int k = 0; k < K_COUNT; k++)
        if (k == K_ALL || k == g_kind || kind_count(k))
            v.push_back(k);
    return v;
}

// Places in g_mods the list shows; g_sel stays a place in g_mods.
std::vector<int> shown() {
    std::vector<int> v;
    for (int i = 0; i < (int)g_mods.size(); i++)
        if (shows(g_mods[i], g_kind))
            v.push_back(i);
    return v;
}

// kind_of(): what says most about it, "+" when it brings more.
std::string kind_label(const Mod &m) {
    if (m.contents.empty())
        return "Nothing";
    return m.contents.size() == 1 ? m.contents[0] : m.contents[0] + " +";
}

bool missing_dep(const Mod &m) {
    for (auto &d : m.deps)
        if (index_of(d) < 0)
            return true;
    return false;
}

int update_count() {
    int n = 0;
    for (auto &u : g_upd)
        n += !u.empty();
    return n;
}

// ponytail: one icon decode and one folder walk per frame on the UI thread, so a long list fills in over a few
// frames; move them to a worker if a big Mods folder makes the list stutter.
std::map<std::string, gfx::Image> g_icons;          // folder -> its icon.png (empty = none)
std::map<std::string, unsigned long long> g_sizes; // folder -> bytes on disk

void clear_caches() {
    g_icons.clear();
    g_sizes.clear();
}

void fill_caches(const std::vector<int> &visible) {
    for (int i : visible) {
        const std::string &f = g_mods[i].folder;
        if (g_icons.count(f))
            continue;
        std::string data;
        gfx::Image img;
        if (!util::read_file(std::string(MODS_DIR) + "/" + f + "/icon.png", data) || data.size() > (4u << 20) ||
            !gfx::decode_image(data.data(), data.size(), S(52), img))
            img = gfx::Image();
        g_icons[f] = std::move(img);
        break;
    }
    for (auto &m : g_mods)
        if (!g_sizes.count(m.folder)) {
            bool capped = false;
            g_sizes[m.folder] = mod_manager::folder_size(m.folder, &capped);
            break;
        }
}

std::string size_of(const std::string &folder) {
    auto it = g_sizes.find(folder);
    return it == g_sizes.end() ? "" : util::human_size(it->second);
}

void mod_icon(const Mod &m, int x, int y, int size) {
    auto it = g_icons.find(m.folder);
    if (it != g_icons.end() && it->second.w) {
        gfx::draw_image(it->second, x, y, size, size, ui::CARD);
        return;
    }
    gfx::round_rect(x, y, size, size, S(4), ui::CARD_GREY);
    gfx::Font &f = size > S(40) ? gfx::big_font() : gfx::bold_font();
    std::string letter = m.title.empty() ? "?" : m.title.substr(0, 1);
    gfx::text_top(f, x + (size - gfx::text_width(f, letter)) / 2, y + (size - f.size) / 2 - 2, letter, ui::MUTED);
}

// ---- MY MODS: drawing ----
const Color kChosen = {28, 38, 52}, kSide = {31, 31, 34}, kBody = {196, 201, 210};

// installed_row(): switch, icon, name over "author  /  kind", pills, size on disk, the row's menu.
void mod_row(int i, int x, int y, int w, bool chosen) {
    const Mod &m = g_mods[i];
    const int h = S(56);
    if (chosen) {
        gfx::rect(x, y, w, h, kChosen);
        gfx::rect(x, y, S(3), h, ui::BLUE);
        for (int r = 0; r < 3; r++) // the grip: L2/R2 move it
            for (int c = 0; c < 2; c++)
                gfx::circle(x + S(10) + c * S(5), y + h / 2 + (r - 1) * S(5), 1.6f, ui::MUTED);
    }
    gfx::fill(x, y + h - 1, w, 1, ui::LINE, ui::LINE_A);
    ui::draw_switch(x + S(26), y + (h - ui::SWITCH_H) / 2, m.enabled, false);
    mod_icon(m, x + S(80), y + (h - S(30)) / 2, S(30));

    int r = x + w - S(10);
    ui::more_dots(r - S(28), y + (h - S(28)) / 2, S(28), false);
    r -= S(28) + S(10);
    gfx::Font &sf = gfx::small_font(), &bf = gfx::bold_font(), &cf = gfx::caption_font();
    std::string size = size_of(m.folder);
    gfx::text_top(sf, r - gfx::text_width(sf, size), y + (h - sf.size) / 2 - 2, size, ui::MUTED);
    r -= S(112);
    const std::string &upd = g_upd[i];
    if (!upd.empty()) {
        r -= S(84);
        ui::button(r, y + (h - S(26)) / 2, S(84), S(26), "UPDATE", ui::PRIMARY);
        r -= S(10);
    }
    auto pill = [&](const char *label, Color fill) {
        const int bw = ui::badge_width(label);
        r -= bw;
        ui::badge(r, y + (h - ui::badge_height()) / 2, label, fill, ui::INK);
        r -= S(6);
    };
    if (g_conf.loses_to.count(m.folder))
        pill("CONFLICT", ui::WARN);
    if (missing_dep(m))
        pill("MISSING DEP", ui::DANGER);

    const int nx = x + S(126), top = y + (h - (bf.size + S(3) + cf.size)) / 2 - 1;
    const int room = r - S(10) - nx;
    const int tail = upd.empty() ? 0 : S(32) + gfx::text_width(sf, "v" + upd);
    const int nw = std::min(gfx::text_width(bf, m.title), room - tail);
    gfx::text_top(bf, nx, top, m.title, m.enabled ? ui::TEXT : ui::MUTED, nw);
    if (!upd.empty()) { // "-> vX" after the name
        ui::arrow(nx + nw + S(22), top + bf.size / 2 + 1, ui::BLUE);
        gfx::text_top(sf, nx + nw + S(30), top + 1, "v" + upd, ui::BLUE);
    }
    std::string owner = mod_manager::owner_of(m.folder);
    gfx::text_top(cf, nx, top + bf.size + S(3), (owner.empty() ? "" : owner + "  /  ") + kind_label(m), ui::MUTED, room);
}

// updates_bar(): how many mods Thunderstore has newer, and UPDATE ALL. Returns the height it took.
int updates_bar(int x, int y, int w) {
    const int n = update_count(), h = S(42);
    if (!n && g_seen_loaded)
        return 0;
    gfx::Font &bf = gfx::bold_font(), &sf = gfx::small_font();
    gfx::fill(x, y, w, h, ui::BLUE, n ? 20 : 8);
    gfx::rect(x, y, S(3), h, n ? ui::BLUE : ui::MUTED);
    const std::string label = n ? "TOUCHPAD  UPDATE ALL (" + std::to_string(n) + ")" : "TOUCHPAD  CHECK FOR UPDATES";
    const int bw = ui::hint_width(sf, label) + S(32), ty = y + (h - bf.size) / 2 - 2;
    ui::button(x + w - S(8) - bw, y + S(7), bw, h - S(14), label, n ? ui::PRIMARY : ui::PLAIN);
    if (!n) {
        gfx::text_top(sf, x + S(16), ty + 1, "Updates not checked: the Thunderstore list is not loaded yet.", ui::MUTED, w - bw - S(40));
        return h + S(10);
    }
    std::string head = std::to_string(n) + (n == 1 ? " UPDATE" : " UPDATES");
    gfx::text_top(bf, x + S(16), ty, head, ui::BLUE);
    std::string names;
    for (size_t i = 0; i < g_mods.size(); i++)
        if (!g_upd[i].empty())
            names += (names.empty() ? "" : ", ") + g_mods[i].title;
    const int nx = x + S(16) + gfx::text_width(bf, head) + S(14);
    gfx::text_top(sf, nx, ty + 1, names, ui::MUTED, x + w - bw - S(24) - nx);
    return h + S(10);
}

int divider(int x, int y, int w) {
    gfx::fill(x, y + S(10), w, 1, ui::LINE, ui::LINE_A);
    return y + S(21);
}

// mod_side_panel(): the picked mod, its facts and what can be done with it.
void side_panel(int x, int y, int w, int h, bool picked) {
    gfx::round_rect(x, y + 1, w - 1, h - 2, S(6), kSide, 255, 2);
    gfx::fill(x, y, 1, h, ui::LINE, ui::LINE_A);
    const int pad = S(16), cx = x + pad, cw = w - pad * 2;
    gfx::Font &bf = gfx::bold_font(), &sf = gfx::small_font(), &cf = gfx::caption_font();
    int cy = y + pad;
    if (!picked) {
        gfx::text_top(bf, cx, cy, "NO MOD PICKED", ui::MUTED);
        ui::wrapped_text(sf, cx, cy + bf.size + S(10) + gfx::ascent(sf), cw, "Pick a mod in the list to see it here.", ui::MUTED,
                         kSide, sf.size + 6);
        return;
    }
    const Mod &m = g_mods[g_sel];
    const std::string &upd = g_upd[g_sel];
    mod_icon(m, cx, cy, S(52));
    const int tx = cx + S(52) + S(12), tw = cx + cw - tx;
    gfx::text_top(bf, tx, cy + S(6), m.title, ui::TEXT, tw);
    std::string owner = mod_manager::owner_of(m.folder);
    gfx::text_top(cf, tx, cy + S(6) + bf.size + S(4), (owner.empty() ? "" : "by " + owner + "  /  ") + kind_label(m), ui::MUTED, tw);
    cy += S(52) + S(14);
    if (!m.description.empty())
        cy += ui::wrapped_text(sf, cx, cy + gfx::ascent(sf), cw, m.description, kBody, kSide, sf.size + 6, 5) + S(4);

    auto warn = [&](const std::string &s, Color c) {
        cy += ui::wrapped_text(sf, cx, cy + gfx::ascent(sf), cw, s, c, kSide, sf.size + 6, 2) + S(2);
    };
    if (!m.enabled)
        warn("Turned off: the game leaves it out.", ui::MUTED);
    auto lt = g_conf.loses_to.find(m.folder);
    if (lt != g_conf.loses_to.end() && !lt->second.empty())
        warn("Loses " + std::to_string(lt->second.begin()->second) + " file(s) to " + lt->second.begin()->first + ", higher in the list.",
             ui::WARN);
    for (auto &d : m.deps)
        if (index_of(d) < 0) {
            warn("Needs " + d + ", not installed. TRIANGLE installs it again with what it needs.", ui::DANGER);
            break;
        }
    cy = divider(cx, cy, cw);

    // facts: name, value, note
    auto fact = [&](const char *name, const std::string &value, const std::string &note, Color note_c) {
        gfx::text_top(cf, cx, cy + 3, name, ui::MUTED);
        gfx::text_top(sf, cx + S(118), cy, value, ui::TEXT, cw - S(118));
        if (!note.empty())
            gfx::text_top(cf, cx + cw - gfx::text_width(cf, note), cy + 3, note, note_c);
        cy += sf.size + S(10);
    };
    std::string size = size_of(m.folder);
    fact("ON DISK", size.empty() ? "counting..." : size, "", ui::MUTED);
    std::string note = !g_seen_loaded                              ? "Not checked"
                       : !upd.empty()                              ? "v" + upd + " is out"
                       : mod_manager::find_package(m.folder, *E.listing) ? "Up to date"
                                                                    : "Not listed";
    fact("VERSION", m.version.empty() ? "-" : "v" + m.version, note, upd.empty() ? ui::MUTED : ui::BLUE);
    fact("LOAD ORDER", std::to_string(g_sel + 1) + " of " + std::to_string(g_mods.size()), "", ui::MUTED);
    if (!m.deps.empty())
        fact("NEEDS", std::to_string(m.deps.size()) + (m.deps.size() == 1 ? " mod" : " mods"), "", ui::MUTED);
    cy = divider(cx, cy - S(6), cw);

    const int bh = S(34);
    if (!upd.empty()) {
        ui::button(cx, cy, cw, bh, "TRIANGLE  UPDATE TO v" + upd, ui::PRIMARY);
        cy += bh + S(8);
    }
    ui::button(cx, cy, cw, bh, "OPTIONS  README AND DETAILS", ui::PLAIN);
    ui::button(cx, y + h - pad - bh, cw, bh, "SQUARE  UNINSTALL", ui::DANGER_OUTLINE);
}

void draw_list(const ui::Page &p) {
    const int x = p.edge, w = p.right - p.edge;
    int y = p.content_top;
    std::vector<int> view = shown();

    const int tall = S(30);
    auto kinds = kinds_offered();
    int sx = x;
    for (size_t k = 0; k < kinds.size(); k++)
        sx += ui::segment(sx, y, tall, kKindNames[kinds[k]], std::to_string(kind_count(kinds[k])), kinds[k] == g_kind, false,
                          kinds.size() == 1 ? 0 : k == 0 ? 1 : k + 1 == kinds.size() ? 3 : 2);
    if (kinds.size() > 1)
        ui::hint_text(gfx::caption_font(), sx + S(12), y + tall / 2 + 6, "LEFT/RIGHT", ui::MUTED, ui::PAGE);
    y += tall + S(10);
    y += updates_bar(x, y, w);

    const int box_h = p.foot_y - S(8) - y, side = std::clamp((int)(w * 0.32f), S(300), S(390)), lw = w - side;
    gfx::round_rect(x, y, w, box_h, S(6), ui::CARD, ui::CARD_A);
    int pos = -1;
    for (size_t k = 0; k < view.size(); k++)
        if (view[k] == g_sel)
            pos = (int)k;
    gfx::Font &sf = gfx::small_font();
    if (view.empty()) {
        ui::hint_text(sf, x + S(20), y + S(30) + gfx::ascent(sf),
                      g_mods.empty() ? "No mod installed yet. R1 opens GET MODS, the Thunderstore list." : "No mod of this kind.",
                      ui::MUTED, ui::CARD, lw - S(40));
    } else {
        const int rh = S(56), visible = std::max(1, box_h / rh), n = (int)view.size();
        const int first = std::max(0, std::min(pos - visible / 2, n - visible));
        std::vector<int> on_screen;
        for (int k = first; k < std::min(n, first + visible); k++) {
            mod_row(view[k], x + 1, y + (k - first) * rh, lw - 1, k == pos);
            on_screen.push_back(view[k]);
        }
        ui::scrollbar(x + lw - S(8), y + S(4), box_h - S(8), first, visible, n);
        fill_caches(on_screen);
    }
    side_panel(x + lw, y, side, box_h, pos >= 0);
    gfx::round_outline(x, y, w, box_h, S(6), ui::LINE, ui::LINE_A);

    if (!g_mods.empty()) { // mods_totals()
        int on = 0;
        unsigned long long disk = 0;
        bool all = true;
        for (auto &m : g_mods) {
            on += m.enabled;
            auto it = g_sizes.find(m.folder);
            if (it == g_sizes.end())
                all = false;
            else
                disk += it->second;
        }
        ui::page_foot(p, std::to_string(on) + " of " + std::to_string(g_mods.size()) + " on" +
                             (all ? "        " + util::human_size(disk) + " on disk" : ""));
    }
}

void draw_details(const ui::Page &p) {
    const int x = p.edge, w = p.right - p.edge, y0 = p.content_top, h = p.foot_y - S(8) - y0;
    gfx::round_rect(x, y0, w, h, S(6), ui::CARD, ui::CARD_A);
    gfx::round_outline(x, y0, w, h, S(6), ui::LINE, ui::LINE_A);
    int y = y0 + S(14), i = g_det_scroll, n = (int)g_det.size();
    for (; i < n; i++) {
        const Line &l = g_det[i];
        gfx::Font &f = l.big ? gfx::big_font() : gfx::small_font();
        const int step = l.big ? f.size + S(10) : f.size + 8;
        if (y + step > y0 + h - S(10))
            break;
        gfx::text_top(f, x + S(20), y, l.text, l.color, w - S(40));
        y += step;
    }
    if (i < n || g_det_scroll > 0)
        ui::page_foot(p, std::to_string(g_det_scroll + 1) + " / " + std::to_string(n));
}

// ---- PROFILES (reference gui_mods_profiles.cpp profiles_page) ----
void profile_row(int k, int x, int y, int w, bool chosen) {
    const auto &pr = g_store.list[k];
    const int h = S(64);
    if (chosen) {
        gfx::rect(x, y, w, h, kChosen);
        gfx::rect(x, y, S(3), h, ui::BLUE);
    }
    gfx::fill(x, y + h - 1, w, 1, ui::LINE, ui::LINE_A);
    // profile_picture(): its first letter in a disc
    const int d = S(40), px = x + S(18), py = y + (h - d) / 2;
    gfx::circle(px + d / 2.0f, py + d / 2.0f, d / 2.0f, ui::CARD_GREY);
    gfx::Font &tf = gfx::tile_font(), &bf = gfx::bold_font(), &cf = gfx::caption_font();
    std::string letter = pr.name.empty() ? "?" : pr.name.substr(0, 1);
    gfx::text_top(tf, px + (d - gfx::text_width(tf, letter)) / 2, py + (d - tf.size) / 2 - 3, letter, ui::TEXT);

    int r = x + w - S(16);
    auto pill = [&](const std::string &label, Color fill) {
        const int bw = ui::badge_width(label);
        r -= bw;
        ui::badge(r, y + (h - ui::badge_height()) / 2, label, fill, ui::INK);
        r -= S(8);
    };
    size_t missing = profiles::apply(pr, as_profile_mods(), g_store.keep_others).missing.size();
    if (k < (int)g_in_use.size() && g_in_use[k])
        pill("IN USE", ui::GOOD);
    if (missing)
        pill(std::to_string(missing) + " TO DOWNLOAD", ui::WARN);
    if (pr.name == g_store.active && !(k < (int)g_in_use.size() && g_in_use[k]))
        pill("LAST LOADED", ui::CARD_GREY);

    const int tx = px + d + S(14), top = y + (h - (bf.size + S(4) + cf.size)) / 2 - 1;
    gfx::text_top(bf, tx, top, pr.name, ui::TEXT, r - S(10) - tx);
    std::string list;
    int on = 0;
    for (auto &m : pr.mods)
        if (m.enabled) {
            on++;
            list += (list.empty() ? "" : ", ") + m.name;
        }
    gfx::text_top(cf, tx, top + bf.size + S(4),
                  std::to_string(pr.mods.size()) + (pr.mods.size() == 1 ? " mod" : " mods") + ", " + std::to_string(on) + " on" +
                      (list.empty() ? "" : ":  " + list),
                  ui::MUTED, r - S(10) - tx);
}

void draw_profiles(const ui::Page &p) {
    const int x = p.edge, w = p.right - p.edge, bh = S(34);
    int y = p.content_top;
    ui::button(x, y, S(200), bh, "+  NEW PROFILE", ui::PRIMARY, g_psel == 0);
    ui::button(x + S(210), y, S(180), bh, "IMPORT CODE", ui::PLAIN, g_psel == 1);
    gfx::Font &sf = gfx::small_font();
    const std::string keep = "Loading a profile keeps my other mods";
    const int swx = x + w - ui::SWITCH_W - S(4);
    gfx::text_top(sf, swx - S(14) - gfx::text_width(sf, keep), y + (bh - sf.size) / 2 - 2, keep, ui::TEXT);
    ui::draw_switch(swx, y + (bh - ui::SWITCH_H) / 2, g_store.keep_others, g_psel == 2);
    y += bh + S(12);
    gfx::text_top(gfx::caption_font(), x, y, "Saved sets of mods: on or off, order and version. Their codes work in r2modman and ReSkate.",
                  ui::MUTED);
    y += gfx::caption_font().size + S(8);

    const int box_h = p.foot_y - S(8) - y, rh = S(64), n = (int)g_store.list.size();
    gfx::round_rect(x, y, w, box_h, S(6), ui::CARD, ui::CARD_A);
    if (!n) {
        ui::wrapped_text(sf, x + S(20), y + S(30) + gfx::ascent(sf), w - S(40),
                         "No profile yet. Set up MY MODS the way you like, then NEW PROFILE saves it under a name.", ui::MUTED,
                         ui::CARD, sf.size + 6);
    } else {
        const int visible = std::max(1, box_h / rh), pos = g_psel - kProfileActions;
        const int first = std::max(0, std::min(pos - visible / 2, n - visible));
        for (int k = first; k < std::min(n, first + visible); k++)
            profile_row(k, x + 1, y + (k - first) * rh, w - 2, k == pos);
        ui::scrollbar(x + w - S(8), y + S(4), box_h - S(8), first, visible, n);
    }
    gfx::round_outline(x, y, w, box_h, S(6), ui::LINE, ui::LINE_A);
    ui::page_foot(p, std::to_string(n) + (n == 1 ? " profile" : " profiles") +
                         (g_store.active.empty() ? "" : "        last loaded: " + g_store.active));
}

void draw_modal() {
    ui::scrim(190);
    const int w = 1100, h = 420, x = (gfx::W - w) / 2, y = (gfx::H - h) / 2, pad = 40;
    gfx::round_rect(x, y, w, h, S(8), ui::CARD);
    gfx::round_outline(x, y, w, h, S(8), ui::LINE, ui::LINE_A);
    gfx::Font &tf = gfx::big_font(), &sf = gfx::small_font();
    gfx::text_top(tf, x + pad, y + pad, g_modal.title, ui::TEXT, w - pad * 2);
    int ty = y + pad + tf.size + 24;
    for (auto &l : g_modal.lines)
        ty += ui::wrapped_text(sf, x + pad, ty + gfx::ascent(sf), w - pad * 2, l, kBody, ui::CARD, sf.size + 8, 3) + 6;
    const int bh = S(36), by = y + h - pad - bh;
    int bx = x + pad;
    auto btn = [&](const std::string &label, ui::ButtonStyle s) {
        const int bw = ui::hint_width(sf, label) + S(40);
        ui::button(bx, by, bw, bh, label, s);
        bx += bw + S(12);
    };
    if (!g_modal.cross.empty())
        btn("CROSS  " + g_modal.cross, ui::PRIMARY);
    if (!g_modal.square.empty())
        btn("SQUARE  " + g_modal.square, ui::PLAIN);
    btn(g_modal.on_cross ? "CIRCLE  Cancel" : "CIRCLE  Close", ui::PLAIN);
}

} // namespace

void init(const Env &env) {
    E = env;
    g_store = profiles::load();
}

void rescan_later() { g_dirty = true; }

void refresh() {
    g_view = V_LIST;
    g_modal.open = false;
    g_store = profiles::load();
    clear_caches();
    rescan();
}

int page() { return g_view == V_PROFILES ? 2 : 0; }
void show(int p) { g_view = p == 2 ? V_PROFILES : V_LIST; }

void tiles(const ui::Page &p, int shown_page) {
    const int gap = S(8), upd = update_count();
    // Each tile fits its label and count (a 4-digit GET MODS count overran a fixed width).
    auto width = [](const char *label, const std::string &count) {
        return std::max(S(196), gfx::text_width(gfx::tile_font(), label) + S(16) + S(14) +
                                    (count.empty() ? 0 : S(14) + ui::badge_width(count)));
    };
    const std::string c0 = std::to_string(upd ? upd : (int)g_mods.size()),
                      c1 = browse::count()                        ? std::to_string(browse::count())
                           : E.listing_loaded && *E.listing_loaded ? std::to_string(E.listing->size())
                                                                   : "",
                      c2 = std::to_string(g_store.list.size());
    const int w0 = width("MY MODS", c0), w1 = width("GET MODS", c1), w2 = width("PROFILES", c2);
    const int x1 = p.rail_x + w0 + gap, x2 = x1 + w1 + gap;
    ui::nav_tile(p.rail_x, p.top, w0, "MY MODS", shown_page == 0, false, c0, upd > 0);
    ui::nav_tile(x1, p.top, w1, "GET MODS", shown_page == 1, false, c1);
    ui::nav_tile(x2, p.top, w2, "PROFILES", shown_page == 2, false, c2);
    gfx::Font &sf = gfx::body_font();
    ui::hint_text(sf, x2 + w2 + S(14), p.top + ui::NAV_H / 2 + (int)(sf.size * 0.36f), "L1  R1", ui::MUTED, ui::PAGE);
}

void draw(const ui::Page &p) {
    std::vector<std::function<void()>> todo;
    {
        std::lock_guard<std::mutex> l(g_pm);
        todo.swap(g_pending);
    }
    for (auto &f : todo)
        f();
    if (g_dirty.exchange(false)) {
        clear_caches();
        rescan();
        if (g_view == V_DETAILS)
            open_details(g_det_folder);
    }
    if (E.listing_loaded && *E.listing_loaded != g_seen_loaded)
        recompute_updates();
    if (!g_conf.done) { // a finished scan appears in the list on its own
        auto c = mod_manager::conflicts();
        if (c.done) {
            g_conf = c;
            if (g_view == V_DETAILS)
                open_details(g_det_folder);
        }
    }
    switch (g_view) {
    case V_LIST: draw_list(p); break;
    case V_DETAILS: draw_details(p); break;
    case V_PROFILES: draw_profiles(p); break;
    }
    if (g_modal.open)
        draw_modal();
}

const char *hint() {
    if (g_modal.open)
        return g_modal.on_cross ? "CROSS  Confirm      CIRCLE  Cancel" : "CROSS  Close";
    switch (g_view) {
    case V_DETAILS: return "UP/DOWN  Scroll      CROSS  On/off      TRIANGLE  Update      SQUARE  Uninstall      CIRCLE  Back";
    case V_PROFILES:
        return g_psel < kProfileActions
                   ? "D-PAD  Move      CROSS  Select      L1/R1  Pages      CIRCLE  Back"
                   : "CROSS  Load      TRIANGLE  Get code      SQUARE  Delete      L2  Replace      R2  Rename      L1/R1  Pages      CIRCLE  Back";
    default:
        return "CROSS  On/off      TRIANGLE  Update      SQUARE  Uninstall      OPTIONS  Details      LEFT/RIGHT  Kind      L2/R2  Move      "
               "L1/R1  Pages      CIRCLE  Back";
    }
}

bool at_root() { return g_view != V_DETAILS && !g_modal.open; }

bool on_button(unsigned b) {
    if (g_modal.open) {
        if ((b & ORBIS_PAD_BUTTON_CROSS) && g_modal.on_cross) {
            auto f = g_modal.on_cross;
            g_modal.open = false;
            f();
        } else if ((b & ORBIS_PAD_BUTTON_SQUARE) && g_modal.on_square) {
            auto f = g_modal.on_square;
            g_modal.open = false;
            f();
        } else if (b & (ORBIS_PAD_BUTTON_CIRCLE | ORBIS_PAD_BUTTON_CROSS)) {
            g_modal.open = false;
        }
        return true;
    }
    int dy = ((b & ORBIS_PAD_BUTTON_DOWN) ? 1 : 0) - ((b & ORBIS_PAD_BUTTON_UP) ? 1 : 0);
    int dx = ((b & ORBIS_PAD_BUTTON_RIGHT) ? 1 : 0) - ((b & ORBIS_PAD_BUTTON_LEFT) ? 1 : 0);
    if (g_view == V_DETAILS) {
        g_det_scroll = std::max(0, std::min(g_det_scroll + dy * 3, (int)g_det.size() - 1));
        int i = index_of(g_det_folder);
        if (b & ORBIS_PAD_BUTTON_CIRCLE)
            g_view = V_LIST;
        else if (i < 0)
            g_view = V_LIST;
        else if (b & ORBIS_PAD_BUTTON_CROSS)
            toggle(i), open_details(g_det_folder);
        else if (b & ORBIS_PAD_BUTTON_SQUARE)
            ask_remove(g_det_folder);
        else if (b & ORBIS_PAD_BUTTON_TRIANGLE)
            do_update({g_det_folder});
        return true;
    }
    if (g_view == V_PROFILES) {
        int n = kProfileActions + (int)g_store.list.size();
        if (g_psel < kProfileActions) // the buttons and the switch sit in a row above the list
            g_psel = dy > 0 ? (n > kProfileActions ? kProfileActions : g_psel) : std::max(0, std::min(g_psel + dx, kProfileActions - 1));
        else
            g_psel = std::max(dy < 0 && g_psel == kProfileActions ? 0 : kProfileActions, std::min(g_psel + dy, n - 1));
        int k = g_psel - kProfileActions;
        if (b & ORBIS_PAD_BUTTON_CROSS)
            profiles_activate();
        else if (k >= 0 && (b & ORBIS_PAD_BUTTON_TRIANGLE))
            export_code(k);
        else if (k >= 0 && (b & ORBIS_PAD_BUTTON_SQUARE))
            ask_delete_profile(k);
        else if (k >= 0 && (b & ORBIS_PAD_BUTTON_L2))
            ask_overwrite_profile(k);
        else if (k >= 0 && (b & ORBIS_PAD_BUTTON_R2))
            rename_profile(k);
        return true;
    }
    if (dx) {
        auto kinds = kinds_offered();
        int at = 0;
        for (size_t k = 0; k < kinds.size(); k++)
            if (kinds[k] == g_kind)
                at = (int)k;
        g_kind = kinds[std::max(0, std::min(at + dx, (int)kinds.size() - 1))];
    }
    std::vector<int> view = shown();
    if (b & ORBIS_PAD_BUTTON_TOUCH_PAD) {
        update_all();
        return true;
    }
    if (view.empty())
        return true;
    int pos = 0;
    for (size_t k = 0; k < view.size(); k++)
        if (view[k] == g_sel)
            pos = (int)k;
    g_sel = view[std::max(0, std::min(pos + dy, (int)view.size() - 1))];
    if (b & ORBIS_PAD_BUTTON_CROSS)
        toggle(g_sel);
    else if (b & ORBIS_PAD_BUTTON_OPTIONS)
        open_details(g_mods[g_sel].folder);
    else if (b & ORBIS_PAD_BUTTON_SQUARE)
        ask_remove(g_mods[g_sel].folder);
    else if (b & ORBIS_PAD_BUTTON_TRIANGLE) {
        if (!g_upd[g_sel].empty() || missing_dep(g_mods[g_sel]))
            do_update({g_mods[g_sel].folder});
        else
            toast(g_seen_loaded ? "No update for this mod." : "Press TOUCHPAD to check Thunderstore for updates.");
    } else if (b & (ORBIS_PAD_BUTTON_L2 | ORBIS_PAD_BUTTON_R2)) {
        if (g_kind != K_ALL)
            toast("Show All to change the load order.");
        else
            move_mod((b & ORBIS_PAD_BUTTON_L2) ? -1 : 1);
    }
    return true;
}

} // namespace mods_panel
