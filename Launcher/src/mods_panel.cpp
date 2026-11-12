// SPDX-License-Identifier: GPL-3.0-or-later
#include "mods_panel.h"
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
                mods::set_enabled(m.folder, e.enabled);
                m.enabled = e.enabled;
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

// ---- drawing ----
struct Seg {
    std::string text;
    Color color;
};

void draw_row(int ry, int x, int w, bool is_sel, const std::string &left, Color left_color, const std::vector<Seg> &right) {
    const int rh = 62;
    Color bg = is_sel ? SEL : PANEL;
    ui::tile(x, ry, w, rh, bg);
    if (is_sel)
        gfx::rect(x, ry, 6, rh, ACCENT);
    int rx = x + w - 24, total = 0;
    for (auto it = right.rbegin(); it != right.rend(); ++it) {
        if (it->text.empty())
            continue;
        int tw = gfx::text_width(gfx::body_font(), it->text);
        rx -= tw;
        gfx::text(gfx::body_font(), rx, ry + 41, it->text, it->color, bg);
        rx -= 28;
        total += tw + 28;
    }
    gfx::text(gfx::body_font(), x + 24, ry + 41, left, left_color, bg, w - total - 80);
}

template <class F> void draw_window(int n, int &sel, F row) {
    const int rh = 62, visible = 11;
    if (n == 0)
        return;
    sel = std::max(0, std::min(sel, n - 1));
    int first = std::max(0, std::min(sel - visible / 2, n - visible));
    for (int i = 0; i < visible && first + i < n; i++)
        row(first + i, 215 + i * (rh + 6), first + i == sel);
}

void draw_modal() {
    ui::scrim(190);
    gfx::fill(300, 280, 1320, 420, PANEL, 245);
    gfx::text(gfx::title_font(), 340, 350, g_modal.title, TEXT, PANEL, 1240);
    int y = 410;
    for (auto &l : g_modal.lines)
        for (auto &w : wrap(l, 1240)) {
            gfx::text(gfx::small_font(), 340, y, w, DIM, PANEL, 1240);
            y += 30;
        }
    std::string btn;
    if (!g_modal.cross.empty())
        btn += "CROSS: " + g_modal.cross + "   ";
    if (!g_modal.square.empty())
        btn += "SQUARE: " + g_modal.square + "   ";
    btn += "CIRCLE: " + std::string(g_modal.on_cross ? "cancel" : "close");
    ui::hint_text(gfx::small_font(), 340, 670, btn, ACCENT, PANEL, 1240);
}

void draw_list() {
    int upd = 0, conf = 0;
    for (size_t i = 0; i < g_mods.size(); i++) {
        upd += !g_upd[i].empty();
        conf += g_conf.loses_to.count(g_mods[i].folder) != 0;
    }
    std::string head = std::to_string(g_mods.size()) + " mod(s), load order top = highest priority";
    if (upd)
        head += "   |   " + std::to_string(upd) + " update(s): TOUCHPAD updates all";
    else if (!g_seen_loaded)
        head += "   |   TOUCHPAD: check for updates";
    if (conf)
        head += "   |   " + std::to_string(conf) + " mod(s) overridden by a conflict";
    gfx::text(gfx::small_font(), 80, 190, head, DIM, BG, 1760);
    if (g_mods.empty()) {
        gfx::text(gfx::body_font(), 80, 260, "No mod installed. Open GET MODS to browse Thunderstore.", DIM, BG);
        return;
    }
    draw_window((int)g_mods.size(), g_sel, [&](int i, int ry, bool s) {
        const Mod &m = g_mods[i];
        std::vector<Seg> right;
        right.push_back({g_upd[i].empty() ? "" : "UPDATE v" + g_upd[i], WARN});
        right.push_back({g_conf.loses_to.count(m.folder) ? "CONFLICT" : "", WARN});
        right.push_back({m.version.empty() ? "" : "v" + m.version, DIM});
        right.push_back({m.enabled ? "ENABLED" : "DISABLED", m.enabled ? OK : DIM});
        draw_row(ry, 80, 1760, s, std::to_string(i + 1) + ".  " + m.title + (m.title == m.folder ? "" : "  (" + m.folder + ")"), TEXT, right);
    });
    if (g_sel < (int)g_mods.size()) {
        const Mod &m = g_mods[g_sel];
        std::string info = m.description;
        Color c = DIM;
        auto lt = g_conf.loses_to.find(m.folder);
        if (lt != g_conf.loses_to.end() && !lt->second.empty()) {
            info = "Overridden by " + lt->second.begin()->first + " on " + std::to_string(lt->second.begin()->second) + " file(s)";
            c = WARN;
        }
        gfx::text(gfx::small_font(), 80, 1010, info, c, BG, 1760);
    }
}

void draw_details() {
    int y = 215, i = g_det_scroll, n = (int)g_det.size();
    for (; i < n; i++) {
        const Line &l = g_det[i];
        int step = l.big ? 46 : 30;
        if (y + step > 1000)
            break;
        gfx::text(l.big ? gfx::body_font() : gfx::small_font(), 80, y + (l.big ? 30 : 20), l.text, l.color, BG, 1760);
        y += step;
    }
    if (i < n || g_det_scroll > 0)
        gfx::text(gfx::small_font(), 1700, 190, std::to_string(g_det_scroll + 1) + "/" + std::to_string(n), DIM, BG);
}

void draw_profiles() {
    gfx::text(gfx::small_font(), 80, 190, "Profiles: saved sets of mods (on/off, order, version). Codes work with r2modman.", DIM, BG, 1760);
    int n = kProfileActions + (int)g_store.list.size();
    draw_window(n, g_psel, [&](int i, int ry, bool s) {
        if (i == 0)
            draw_row(ry, 80, 1760, s, "SAVE CURRENT MODS AS A NEW PROFILE", ACCENT, {{"", DIM}});
        else if (i == 1)
            draw_row(ry, 80, 1760, s, "IMPORT A PROFILE FROM A CODE", ACCENT, {{"Thunderstore profile service", DIM}});
        else if (i == 2)
            draw_row(ry, 80, 1760, s, "Loading a profile keeps my other mods as they are", TEXT,
                     {{g_store.keep_others ? "ON" : "OFF", g_store.keep_others ? OK : DIM}});
        else {
            int k = i - kProfileActions;
            auto &p = g_store.list[k];
            auto cur = as_profile_mods();
            size_t missing = profiles::apply(p, cur, g_store.keep_others).missing.size();
            bool use = k < (int)g_in_use.size() && g_in_use[k];
            draw_row(ry, 80, 1760, s, p.name, TEXT,
                     {{missing ? std::to_string(missing) + " to download" : "", WARN}, {std::to_string(p.mods.size()) + " mod(s)", DIM}, {use ? "IN USE" : "", OK}});
        }
    });
    if (g_psel >= kProfileActions && g_psel - kProfileActions < (int)g_store.list.size()) {
        std::string names;
        for (auto &m : g_store.list[g_psel - kProfileActions].mods)
            if (m.enabled)
                names += (names.empty() ? "" : ", ") + m.name;
        gfx::text(gfx::small_font(), 80, 1010, "On: " + (names.empty() ? std::string("(none)") : names), DIM, BG, 1760);
    }
}

} // namespace

void init(const Env &env) {
    E = env;
    g_store = profiles::load();
}

void refresh() {
    g_view = V_LIST;
    g_modal.open = false;
    g_store = profiles::load();
    rescan();
}

void draw() {
    std::vector<std::function<void()>> todo;
    {
        std::lock_guard<std::mutex> l(g_pm);
        todo.swap(g_pending);
    }
    for (auto &f : todo)
        f();
    if (g_dirty.exchange(false)) {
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
    case V_LIST: draw_list(); break;
    case V_DETAILS: draw_details(); break;
    case V_PROFILES: draw_profiles(); break;
    }
    if (g_modal.open)
        draw_modal();
}

const char *hint() {
    if (g_modal.open)
        return g_modal.on_cross ? "CROSS/SQUARE: confirm   CIRCLE: cancel" : "CROSS/CIRCLE: close";
    switch (g_view) {
    case V_DETAILS: return "UP/DOWN: scroll   CROSS: enable/disable   TRIANGLE: update   SQUARE: remove   CIRCLE: back";
    case V_PROFILES: return "CROSS: load/select   TRIANGLE: get code   SQUARE: delete   L2: replace   R2: rename   CIRCLE: back";
    default:
        return "CROSS: on/off  TRIANGLE: details  SQUARE: remove  L1: update  R1: get mods  L2/R2: move  TOUCHPAD: update all  OPTIONS: profiles  CIRCLE: back";
    }
}

bool at_root() { return g_view == V_LIST && !g_modal.open; }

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
        int n = kProfileActions + (int)g_store.list.size(), k = g_psel - kProfileActions;
        g_psel = std::max(0, std::min(g_psel + dy, n - 1));
        if (b & (ORBIS_PAD_BUTTON_CIRCLE | ORBIS_PAD_BUTTON_OPTIONS))
            g_view = V_LIST;
        else if (b & ORBIS_PAD_BUTTON_CROSS)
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
    int n = (int)g_mods.size();
    g_sel = std::max(0, std::min(g_sel + dy, n - 1));
    if (b & ORBIS_PAD_BUTTON_OPTIONS)
        g_view = V_PROFILES;
    else if (b & ORBIS_PAD_BUTTON_TOUCH_PAD)
        update_all();
    else if (n == 0)
        return true;
    else if (b & ORBIS_PAD_BUTTON_CROSS)
        toggle(g_sel);
    else if (b & ORBIS_PAD_BUTTON_TRIANGLE)
        open_details(g_mods[g_sel].folder);
    else if (b & ORBIS_PAD_BUTTON_SQUARE)
        ask_remove(g_mods[g_sel].folder);
    else if (b & ORBIS_PAD_BUTTON_L1) { // CIRCLE leaves the page (main.cpp), so the per-mod update moved here
        if (!g_upd[g_sel].empty())
            do_update({g_mods[g_sel].folder});
        else
            toast(g_seen_loaded ? "No update for this mod." : "Press TOUCHPAD to check Thunderstore for updates.");
    } else if (b & ORBIS_PAD_BUTTON_L2)
        move_mod(-1);
    else if (b & ORBIS_PAD_BUTTON_R2)
        move_mod(1);
    return true;
}

} // namespace mods_panel
