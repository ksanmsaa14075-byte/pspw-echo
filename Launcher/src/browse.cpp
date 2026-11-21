// SPDX-License-Identifier: GPL-3.0-or-later
#include "browse.h"
#include "config.h"
#include "gfx.h"
#include "ime.h"
#include "json.h"
#include "mod_manager.h"
#include "mods.h"
#include "net.h"
#include "readme.h"
#include "theme.h"
#include "ui.h"
#include "util.h"

#include "miniz.h"
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <orbis/Pad.h>
#include <stdio.h>
#include <string.h>
#include <thread>

using namespace theme;

namespace browse {
namespace {

constexpr char kIndexUrl[] = "https://thunderstore.io/c/reskate/api/v1/package-listing-index/";
constexpr char kIconDir[] = CACHE_DIR "/icons";
constexpr int kIconStore = 128; // decoded icon side (px); the cards draw it at 96, the details panel at 160
constexpr size_t kMaxIcons = 160;

// ---------------------------------------------------------------- data (Thunderstore listing)
struct Version {
    std::string number, download_url, date;
    uint64_t size = 0, downloads = 0;
    std::vector<std::string> deps; // Namespace-Name-1.2.3
};
struct Entry {
    std::string name, title, owner, full_name, date_created, date_updated, icon, description, website, hay;
    std::vector<std::string> cats;
    int rating = 0;
    bool pinned = false, deprecated = false;
    uint64_t downloads = 0;
    std::vector<Version> versions; // newest first, never empty
};

Host g_host;
std::vector<Entry> g_entries;       // written by the listing job only; read when no job runs
std::vector<mods::Package> g_pkgs;  // latest version of each, for dependency resolution in mods::install
bool g_loaded = false;

std::string lower(std::string s) {
    for (auto &c : s)
        if (c >= 'A' && c <= 'Z')
            c = c + 32;
    return s;
}

// Numeric per component: 1.10.0 is newer than 1.9.0.
int compare_versions(const std::string &a, const std::string &b) {
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        unsigned long x = 0, y = 0;
        for (; i < a.size() && a[i] != '.'; i++)
            if (isdigit((unsigned char)a[i]))
                x = x * 10 + (a[i] - '0');
        for (; j < b.size() && b[j] != '.'; j++)
            if (isdigit((unsigned char)b[j]))
                y = y * 10 + (b[j] - '0');
        i++, j++;
        if (x != y)
            return x < y ? -1 : 1;
    }
    return 0;
}

bool plain_name(const std::string &v) {
    if (v.empty())
        return false;
    for (char c : v)
        if (!(isalnum((unsigned char)c) || c == '_'))
            return false;
    return true;
}

std::vector<std::string> strings(const Json &j, const char *key) {
    std::vector<std::string> r;
    if (const Json *a = j.get(key))
        for (auto &x : a->arr)
            if (x.type == Json::Str)
                r.push_back(x.str);
    return r;
}

bool is_nsfw(const Json &p, const std::vector<std::string> &cats) {
    if (p.b("has_nsfw_content"))
        return true;
    for (auto &c : cats)
        if (lower(c) == "nsfw")
            return true;
    return false;
}

// false = skipped (malformed, no usable version, NSFW: never listed, not even as a dependency).
bool parse_package(const Json &p, Entry &e) {
    e.name = p.s("name");
    e.owner = p.s("owner");
    e.full_name = p.s("full_name");
    if (!plain_name(e.name) || !plain_name(e.owner) || e.full_name != e.owner + "-" + e.name)
        return false;
    e.cats = strings(p, "categories");
    if (is_nsfw(p, e.cats))
        return false;
    e.title = e.name;
    std::replace(e.title.begin(), e.title.end(), '_', ' ');
    e.date_created = p.s("date_created");
    e.date_updated = p.s("date_updated");
    e.rating = (int)std::max(0.0, std::min(p.n("rating_score"), 1e9));
    e.pinned = p.b("is_pinned");
    e.deprecated = p.b("is_deprecated");
    if (const Json *vs = p.get("versions"))
        for (auto &v : vs->arr) {
            if (v.type != Json::Obj || (v.get("is_active") && !v.b("is_active")))
                continue;
            Version k;
            k.number = v.s("version_number");
            k.download_url = v.s("download_url");
            if (k.number.empty() || k.download_url.compare(0, 8, "https://") != 0)
                continue;
            k.date = v.s("date_created");
            k.size = (uint64_t)v.n("file_size");
            k.downloads = (uint64_t)v.n("downloads");
            k.deps = strings(v, "dependencies");
            e.downloads += k.downloads;
            if (e.versions.empty() || compare_versions(k.number, e.versions[0].number) > 0) {
                std::string ic = v.s("icon");
                e.icon = ic.compare(0, 8, "https://") == 0 ? ic : "";
                e.description = readme::ascii(v.s("description"));
                e.website = v.s("website_url");
            }
            e.versions.push_back(std::move(k));
        }
    if (e.versions.empty())
        return false;
    std::stable_sort(e.versions.begin(), e.versions.end(),
                     [](const Version &a, const Version &b) { return compare_versions(a.number, b.number) > 0; });
    e.hay = lower(e.title + "\n" + e.owner + "\n" + e.description);
    return true;
}

// Splits a top-level JSON array and parses one package at a time (memory stays small).
bool parse_listing(const std::string &body, std::vector<Entry> &out, const Cancel &cancel) {
    size_t i = body.find('[');
    if (i == std::string::npos)
        return false;
    size_t depth = 0, start = 0;
    for (; i < body.size(); i++) {
        char c = body[i];
        if (c == '"') {
            for (i++; i < body.size() && body[i] != '"'; i++)
                if (body[i] == '\\')
                    i++;
        } else if (c == '{') {
            if (depth++ == 0)
                start = i;
        } else if (c == '}' && depth && --depth == 0) {
            if (cancel)
                return false;
            Json p;
            Entry e;
            if (JsonParser::parse(body.substr(start, i - start + 1), p) && parse_package(p, e))
                out.push_back(std::move(e));
        }
    }
    return true;
}

// gzip -> raw. Not gzip: unchanged. Needs the ISIZE trailer, like ReSkate's gunzip.
bool gunzip(std::string &data, size_t limit, std::string &err) {
    const unsigned char *b = (const unsigned char *)data.data();
    if (data.size() < 2 || b[0] != 0x1f || b[1] != 0x8b)
        return true;
    if (data.size() < 18 || b[2] != 8) {
        err = "Unsupported gzip stream.";
        return false;
    }
    unsigned flags = b[3];
    size_t off = 10, n = data.size();
    auto need = [&](size_t more) { return off + more <= n - 8; };
    if (flags & 4) {
        if (!need(2)) goto bad;
        size_t extra = b[off] | (b[off + 1] << 8);
        off += 2;
        if (!need(extra)) goto bad;
        off += extra;
    }
    for (unsigned f : {8u, 16u}) {
        if (!(flags & f))
            continue;
        for (;;) {
            if (!need(1)) goto bad;
            if (b[off++] == 0)
                break;
        }
    }
    if (flags & 2) {
        if (!need(2)) goto bad;
        off += 2;
    }
    {
        auto le32 = [](const unsigned char *p) { return (uint32_t)p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; };
        uint32_t crc = le32(b + n - 8), size = le32(b + n - 4);
        if (size > limit) {
            err = "Listing too large.";
            return false;
        }
        std::string out(size, '\0');
        size_t w = tinfl_decompress_mem_to_mem(&out[0], size, b + off, n - 8 - off, 0);
        if (w == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED || w != size ||
            mz_crc32(MZ_CRC32_INIT, (const unsigned char *)out.data(), size) != crc) {
            err = "Damaged gzip stream.";
            return false;
        }
        data.swap(out);
        return true;
    }
bad:
    err = "Truncated gzip stream.";
    return false;
}

bool get_text(const std::string &url, size_t limit, const Cancel &cancel, std::string &out, std::string &err) {
    if (!net::get(url, &out, "", cancel, nullptr, err))
        return false;
    return gunzip(out, limit, err);
}

// Listing index (gzipped array of gzipped chunks) first, the plain listing when that fails.
bool load_listing(const Progress &prog, const Cancel &cancel, std::string &err) {
    std::vector<Entry> all;
    std::string e1;
    bool ok = false;
    {
        std::string body;
        Json idx;
        prog("Fetching the mod index", -1.0f);
        if (get_text(kIndexUrl, 4 << 20, cancel, body, e1) && JsonParser::parse(body, idx) && idx.type == Json::Arr &&
            !idx.arr.empty()) {
            ok = true;
            for (size_t i = 0; i < idx.arr.size() && ok; i++) {
                const std::string &u = idx.arr[i].str;
                if (idx.arr[i].type != Json::Str || u.compare(0, 8, "https://") != 0) {
                    e1 = "Bad chunk URL.";
                    ok = false;
                    break;
                }
                prog("Fetching mods (" + std::to_string(i + 1) + "/" + std::to_string(idx.arr.size()) + ")", -1.0f);
                std::string chunk;
                ok = get_text(u, 48 << 20, cancel, chunk, e1) && parse_listing(chunk, all, cancel);
                if (!ok && e1.empty())
                    e1 = "Unreadable chunk.";
            }
        } else if (e1.empty()) {
            e1 = "Unreadable index.";
        }
    }
    if (cancel) {
        err = "Cancelled.";
        return false;
    }
    if (!ok || all.empty()) { // fallback: the plain listing (~8 MB)
        all.clear();
        prog("Fetching the mod list", -1.0f);
        std::string body, e2;
        if (!get_text(THUNDERSTORE_LISTING_URL, 64 << 20, cancel, body, e2) || !parse_listing(body, all, cancel)) {
            err = cancel ? "Cancelled." : "Thunderstore: " + (e2.empty() ? e1 : e2);
            return false;
        }
    }
    if (all.empty()) {
        err = "Thunderstore returned no mods.";
        return false;
    }
    std::vector<mods::Package> pk;
    pk.reserve(all.size());
    for (auto &e : all) {
        mods::Package p;
        const Version &v = e.versions[0];
        p.full_name = e.full_name;
        p.title = e.title;
        p.owner = e.owner;
        p.version = v.number;
        p.description = e.description;
        p.download_url = v.download_url;
        p.deps = v.deps;
        p.size = v.size;
        p.downloads = e.downloads;
        pk.push_back(std::move(p));
    }
    g_entries.swap(all);
    g_pkgs.swap(pk);
    g_loaded = true;
    return true;
}

// ---------------------------------------------------------------- icons (download + cache + decode on a worker)
struct Icons {
    std::mutex m;
    std::condition_variable cv;
    std::map<std::string, gfx::Image> done; // empty image = failed, never retried
    std::deque<std::string> queue;          // visible icons, replaced every frame
    std::string loading;
    bool started = false;
} ic;

std::string icon_file(const std::string &url) {
    size_t slash = url.rfind('/');
    std::string n = url.substr(slash == std::string::npos ? 0 : slash + 1);
    for (auto &c : n)
        if (!(isalnum((unsigned char)c) || c == '.' || c == '-' || c == '_'))
            c = '_';
    if (n.empty() || n[0] == '.')
        n.insert(n.begin(), 'i');
    return std::string(kIconDir) + "/" + n;
}

void icon_worker() {
    static Cancel never{false};
    util::mkdirs(kIconDir);
    for (;;) {
        std::string url;
        {
            std::unique_lock<std::mutex> l(ic.m);
            ic.cv.wait(l, [] { return !ic.queue.empty(); });
            url = ic.queue.front();
            ic.queue.pop_front();
            ic.loading = url;
        }
        gfx::Image img;
        std::string file = icon_file(url), data, err;
        if (!util::read_file(file, data) || data.empty()) {
            if (net::get(url, nullptr, file, never, nullptr, err))
                util::read_file(file, data);
        }
        if (data.size() > 6 << 20 || !gfx::decode_image(data.data(), data.size(), kIconStore, img)) {
            img = gfx::Image();
            remove(file.c_str()); // do not keep a broken download
        }
        std::lock_guard<std::mutex> l(ic.m);
        ic.done[url] = std::move(img);
        ic.loading.clear();
    }
}

// Main thread, once per frame: the icons the screen shows. Returns nothing: draw_icon() looks them up.
void want_icons(const std::vector<std::string> &urls) {
    std::lock_guard<std::mutex> l(ic.m);
    if (ic.done.size() > kMaxIcons)
        ic.done.clear();
    ic.queue.clear();
    for (auto &u : urls)
        if (!u.empty() && !ic.done.count(u) && u != ic.loading)
            ic.queue.push_back(u);
    if (!ic.started && !ic.queue.empty()) {
        ic.started = true;
        std::thread(icon_worker).detach();
    }
    if (!ic.queue.empty())
        ic.cv.notify_one();
}

// Draws the icon (or a placeholder square) at size px. Nodes of std::map are stable; only this thread erases.
void draw_icon(const std::string &url, int x, int y, int size, Color bg) {
    const gfx::Image *img = nullptr;
    {
        std::lock_guard<std::mutex> l(ic.m);
        auto it = ic.done.find(url);
        if (it != ic.done.end() && it->second.w > 0)
            img = &it->second;
    }
    if (img)
        gfx::draw_image(*img, x, y, size, size, bg);
    else
        gfx::rect(x, y, size, size, {44, 44, 58});
}

// ---------------------------------------------------------------- view state
enum Mode { M_LIST, M_DETAIL, M_CATS };
Mode g_mode = M_LIST;
std::string g_search;
int g_sort = 1; // 0 updated, 1 downloads, 2 newest, 3 rating, 4 name
const char *kSortNames[5] = {"Last updated", "Most downloaded", "Newest", "Top rated", "Name"};
std::vector<std::string> g_only, g_hidden;
std::vector<int> g_view; // indices in g_entries, filtered and sorted
bool g_dirty = true;
int g_sel = 0;
std::map<std::string, std::string> g_have; // installed folder -> version
bool g_was_busy = false;
bool g_have_valid = false;

int g_ver = 0; // chosen version of the open package (0 = latest)
// README of the open package (reference readme_worker): fetched on a thread of its own, wrapped on the UI thread.
std::mutex g_md_m;
std::string g_md, g_md_key; // guarded by g_md_m: the answer and which package it is for
bool g_md_ok = false, g_md_want = false;
std::string g_rd_key;       // the package the overview wants ("" none)
bool g_rd_loading = false, g_rd_failed = false;
int g_readme_w = 800;       // README column width, set by draw_overview
struct DLine {
    std::string t;
    int kind; // 0 text, 1 heading, 2 code, 3 rule, 4 gap
};
std::vector<DLine> g_rl;
bool g_rl_cut = false;
int g_scroll = 0, g_rl_visible = 10;
// categories screen
std::vector<std::pair<std::string, int>> g_catlist;
int g_catsel = 0;

bool in(const std::vector<std::string> &v, const std::string &s) { return std::find(v.begin(), v.end(), s) != v.end(); }

bool shown_by(const Entry &e) {
    for (auto &c : e.cats)
        if (in(g_hidden, c))
            return false;
    if (g_only.empty())
        return true;
    for (auto &c : e.cats)
        if (in(g_only, c))
            return true;
    return false;
}

void rebuild_view() {
    g_dirty = false;
    std::string q = lower(g_search);
    g_view.clear();
    for (int i = 0; i < (int)g_entries.size(); i++) {
        const Entry &e = g_entries[i];
        if (e.deprecated && !g_have.count(e.full_name))
            continue; // a deprecated package only shows once installed
        if (!shown_by(e))
            continue;
        if (!q.empty() && e.hay.find(q) == std::string::npos)
            continue;
        g_view.push_back(i);
    }
    std::stable_sort(g_view.begin(), g_view.end(), [](int ia, int ib) {
        const Entry &a = g_entries[ia], &b = g_entries[ib];
        if (a.pinned != b.pinned)
            return a.pinned;
        switch (g_sort) {
        case 1: if (a.downloads != b.downloads) return a.downloads > b.downloads; break;
        case 2: if (a.date_created != b.date_created) return a.date_created > b.date_created; break;
        case 3: if (a.rating != b.rating) return a.rating > b.rating; break;
        case 4: break;
        default: if (a.date_updated != b.date_updated) return a.date_updated > b.date_updated; break;
        }
        return lower(a.title) < lower(b.title);
    });
    g_sel = std::max(0, std::min(g_sel, (int)g_view.size() - 1));
}

void reload_installed() {
    g_have.clear();
    for (auto &m : mods::installed())
        g_have[m.folder] = m.version;
    g_have_valid = true;
    g_dirty = true;
}

std::string count_text(uint64_t v) {
    char b[24];
    if (v >= 1000000) snprintf(b, sizeof b, "%.1fM", v / 1e6);
    else if (v >= 10000) snprintf(b, sizeof b, "%lluk", (unsigned long long)v / 1000);
    else if (v >= 1000) snprintf(b, sizeof b, "%.1fk", v / 1e3);
    else snprintf(b, sizeof b, "%llu", (unsigned long long)v);
    return b;
}

std::string date10(const std::string &iso) { return iso.substr(0, 10); }

std::vector<std::string> wrap(gfx::Font &f, const std::string &text, int max_w) {
    std::vector<std::string> out;
    std::string line;
    size_t i = 0;
    while (i <= text.size()) {
        size_t sp = std::min(text.find(' ', i), text.size());
        std::string word = text.substr(i, sp - i);
        i = sp + 1;
        std::string cand = line.empty() ? word : line + " " + word;
        if (gfx::text_width(f, cand) <= max_w) {
            line = cand;
            continue;
        }
        if (!line.empty())
            out.push_back(line);
        line = word;
        while (gfx::text_width(f, line) > max_w && line.size() > 1) { // a word wider than the line: cut it
            size_t k = line.size();
            while (k > 1 && gfx::text_width(f, line.substr(0, k)) > max_w)
                k--;
            out.push_back(line.substr(0, k));
            line = line.substr(k);
        }
    }
    if (!line.empty())
        out.push_back(line);
    return out;
}

const Entry *open_entry() {
    if (g_sel < 0 || g_sel >= (int)g_view.size())
        return nullptr;
    return &g_entries[g_view[g_sel]];
}

mods::Package to_pkg(const Entry &e, const Version &v) {
    mods::Package p;
    p.full_name = e.full_name;
    p.title = e.title;
    p.owner = e.owner;
    p.version = v.number;
    p.description = e.description;
    p.download_url = v.download_url;
    p.deps = v.deps;
    p.size = v.size;
    p.downloads = e.downloads;
    return p;
}

// "INSTALL v1.2.3" / "UPDATE v1.0 > v1.2" / "REINSTALL" / "DOWNGRADE"
std::string action_label(const Entry &e, const Version &v, Color &col) {
    auto it = g_have.find(e.full_name);
    col = ACCENT;
    if (it == g_have.end())
        return "INSTALL v" + v.number;
    if (it->second.empty() || compare_versions(v.number, it->second) > 0)
        return "UPDATE " + (it->second.empty() ? std::string("?") : "v" + it->second) + " > v" + v.number;
    col = WARN;
    return compare_versions(v.number, it->second) == 0 ? "REINSTALL v" + v.number : "DOWNGRADE to v" + v.number;
}

void request_readme(const Entry &e) {
    const std::string key = e.full_name + "-" + e.versions[0].number;
    if (key == g_rd_key && !g_rd_failed)
        return;
    g_rd_key = key;
    g_rl.clear();
    g_rl_cut = false;
    g_scroll = 0;
    g_rd_loading = true;
    g_rd_failed = false;
    std::string err;
    if (!net::init(err)) {
        g_rd_loading = false;
        g_rd_failed = true;
        return;
    }
    // ponytail: one thread per README opened, not cancelled; a worker queue if people flick through many.
    std::thread([url = readme::url(e.owner, e.name, e.versions[0].number), key] {
        static Cancel never{false};
        std::string err, body, md;
        bool ok = net::get(url, &body, "", never, nullptr, err) && readme::parse_answer(body, md);
        std::lock_guard<std::mutex> l(g_md_m);
        g_md_key = key;
        g_md = md;
        g_md_ok = ok;
        g_md_want = true;
    }).detach();
}

void open_detail() {
    const Entry *e = open_entry();
    if (!e)
        return;
    g_ver = 0;
    request_readme(*e);
    g_mode = M_DETAIL;
}

// UI thread, once the README thread answered: wrap the lines (FreeType is not shared with other threads).
void build_readme() {
    std::string md;
    {
        std::lock_guard<std::mutex> l(g_md_m);
        if (!g_md_want || g_md_key != g_rd_key)
            return;
        g_md_want = false;
        g_rd_loading = false;
        g_rd_failed = !g_md_ok;
        md.swap(g_md);
    }
    readme::Doc d = readme::lines(md);
    g_rl.clear();
    g_rl_cut = d.cut;
    gfx::Font &sf = gfx::small_font();
    for (auto &l : d.lines) {
        switch (l.kind) {
        case readme::Line::Heading: g_rl.push_back({l.text, 1}); break;
        case readme::Line::Code: g_rl.push_back({l.text, 2}); break;
        case readme::Line::Rule: g_rl.push_back({"", 3}); break;
        case readme::Line::Gap: g_rl.push_back({"", 4}); break;
        case readme::Line::Bullet: {
            bool first = true;
            for (auto &w : wrap(sf, l.text, g_readme_w - 30)) {
                g_rl.push_back({(first ? "-  " : "   ") + w, 0});
                first = false;
            }
            break;
        }
        default:
            for (auto &w : wrap(sf, l.text, g_readme_w))
                g_rl.push_back({w, 0});
        }
    }
    g_scroll = 0;
}

void open_cats() {
    std::map<std::string, int> m;
    for (auto &e : g_entries)
        if (!e.deprecated || g_have.count(e.full_name))
            for (auto &c : e.cats)
                m[c]++;
    g_catlist.assign(m.begin(), m.end());
    std::sort(g_catlist.begin(), g_catlist.end(),
              [](const std::pair<std::string, int> &a, const std::pair<std::string, int> &b) { return lower(a.first) < lower(b.first); });
    g_catsel = 0;
    g_mode = M_CATS;
}

void install_open() {
    const Entry *e = open_entry();
    if (!e || g_host.busy())
        return;
    if (in(e->cats, "Tools") && !in(e->cats, "Mods"))
        return; // a PC tool (is_tool)
    mods::Package pkg = to_pkg(*e, e->versions[g_ver]);
    g_mode = M_LIST;
    g_host.start_job("Installing mod", [pkg](const Progress &p, const Cancel &c) -> std::string {
        std::string err;
        if (!net::init(err) || !mod_manager::install(pkg, g_pkgs, p, c, err))
            return err;
        return pkg.full_name + " v" + pkg.version + " installed.";
    });
}

void start_fetch() {
    if (g_host.busy())
        return;
    g_host.start_job("Thunderstore", [](const Progress &p, const Cancel &c) -> std::string {
        std::string err;
        if (!net::init(err) || !load_listing(p, c, err))
            return err;
        return "";
    });
}

// ---------------------------------------------------------------- ticked mods (reference browse_page picked/pick)
std::vector<std::string> g_picked; // full names, in the order ticked
int g_visible = 5;                 // rows the list shows, for L2/R2

// Tools (Blender add-ons, utilities) are not game mods: no tick box, nothing to install on a PS4.
bool is_tool(const Entry &e) { return in(e.cats, "Tools") && !in(e.cats, "Mods"); }

void pick(const std::string &name) {
    auto it = std::find(g_picked.begin(), g_picked.end(), name);
    if (it == g_picked.end())
        g_picked.push_back(name);
    else
        g_picked.erase(it);
}

const Entry *entry_named(const std::string &name) {
    for (auto &e : g_entries)
        if (e.full_name == name)
            return &e;
    return nullptr;
}

// TRIANGLE: the ticked mods (newest version of each), or the chosen one when none is ticked; one job installs them in turn.
void install_picked() {
    if (g_host.busy())
        return;
    std::vector<mods::Package> list;
    if (g_picked.empty()) {
        const Entry *e = open_entry();
        if (e && !is_tool(*e))
            list.push_back(to_pkg(*e, e->versions[0]));
    }
    for (auto &n : g_picked)
        if (const Entry *e = entry_named(n))
            list.push_back(to_pkg(*e, e->versions[0]));
    if (list.empty())
        return;
    g_picked.clear();
    g_host.start_job(list.size() == 1 ? "Installing mod" : "Installing mods", [list](const Progress &p, const Cancel &c) -> std::string {
        std::string err;
        if (!net::init(err))
            return err;
        const std::string of = "/" + std::to_string(list.size()) + ") ";
        for (size_t i = 0; i < list.size(); i++) {
            Progress sub = [&](const std::string &m, float f) { p(list.size() == 1 ? m : "(" + std::to_string(i + 1) + of + m, f); };
            if (!mod_manager::install(list[i], g_pkgs, sub, c, err))
                return list[i].full_name + ": " + err;
        }
        return list.size() == 1 ? list[0].full_name + " v" + list[0].version + " installed."
                                : std::to_string(list.size()) + " mods installed.";
    });
}

// ---------------------------------------------------------------- drawing
using ui::BLUE; using ui::CARD; using ui::CARD_A; using ui::CARD_GREY; using ui::DANGER; using ui::GOOD; using ui::INK;
using ui::LINE; using ui::LINE_A; using ui::MUTED; using ui::S;
const Color kChosen = {28, 38, 52}, kBody = {196, 201, 210};

// Default PS4 status of a package from its Thunderstore categories (notes/re/mods_pc_ps4_compat.md). Every
// package is built for the PC's Win32 data: nothing in it loads on PS4 before the plugin's merge converts it.
const char *compat(const Entry &e, Color &c) {
    c = DANGER;
    for (auto &k : e.cats)
        if (k == "Plugins" || k == "Tools" || k == "Camera Mods")
            return "PC ONLY";
    c = WARN;
    for (auto &k : e.cats)
        if (k == "Maps")
            return "NOT ON PS4 YET";
    c = MUTED;
    return "NEEDS PS4 CONVERSION";
}

// browse_page() row: tick box and icon at the left, name and "by owner" over two lines of description and a caption,
// one column at the right for what is done to it.
void draw_row(const Entry &e, int x, int y, int w, bool chosen) {
    const int h = S(98);
    const Color bg = chosen ? kChosen : CARD;
    if (chosen) {
        gfx::rect(x, y, w, h, kChosen);
        gfx::rect(x, y, S(3), h, BLUE);
    }
    gfx::fill(x, y + h - 1, w, 1, LINE, LINE_A);
    const bool tool = is_tool(e);
    if (!tool)
        ui::tick_box(x + S(14), y + (h - ui::TICK) / 2, in(g_picked, e.full_name), false);
    const int icon = S(64), ix = x + S(46), tx = ix + icon + S(16);
    draw_icon(e.icon, ix, y + (h - icon) / 2, icon, bg);

    const Version &v = e.versions[0];
    const int bw = S(132), bh = S(32), bx = x + w - S(16) - bw, by = y + (h - bh) / 2;
    auto it = g_have.find(e.full_name);
    auto centred = [&](const char *label, Color fill) {
        ui::badge(bx + (bw - ui::badge_width(label)) / 2, y + (h - ui::badge_height()) / 2, label, fill, INK);
    };
    if (tool)
        centred("PC TOOL", CARD_GREY);
    else if (it == g_have.end())
        ui::button(bx, by, bw, bh, "INSTALL", ui::PRIMARY);
    else if (it->second.empty() || compare_versions(v.number, it->second) > 0)
        ui::button(bx, by, bw, bh, "UPDATE", ui::PRIMARY);
    else
        centred("INSTALLED", GOOD);

    gfx::Font &bf = gfx::bold_font(), &sf = gfx::small_font(), &cf = gfx::caption_font();
    const int limit = bx - S(18);
    std::string title = e.title + (e.deprecated ? "  (deprecated)" : "");
    const int tw = std::min(gfx::text_width(bf, title), limit - tx);
    gfx::text_top(bf, tx, y + S(8), title, e.deprecated ? WARN : TEXT, tw);
    gfx::text_top(sf, tx + tw + S(8), y + S(8) + 3, "by " + e.owner, MUTED, limit - tx - tw - S(8));
    ui::wrapped_text(sf, tx, y + S(31) + gfx::ascent(sf), limit - tx, e.description, kBody, bg, sf.size + 2, 2);

    Color cc;
    const char *ps4 = compat(e, cc);
    std::string cap = "v" + v.number + (v.size ? "  /  " + util::human_size(v.size) : "") + "  /  " + count_text(e.downloads) +
                      " downloads  /  " + date10(e.date_updated);
    const int cy = y + h - cf.size - S(10), cw = gfx::text_width(cf, cap);
    gfx::text_top(cf, tx, cy, cap, MUTED, limit - tx);
    if (tx + cw + S(20) + gfx::text_width(cf, ps4) < limit)
        gfx::text_top(cf, tx + cw + S(20), cy, ps4, cc);
}

// A box with the pad button that changes it: search, categories, sort.
int tool_box(int x, int y, int w, int h, const std::string &label, bool lit) {
    gfx::round_rect(x, y, w, h, S(4), CARD, CARD_A);
    gfx::round_outline(x, y, w, h, S(4), lit ? BLUE : LINE, lit ? 255 : 62);
    ui::hint_text(gfx::small_font(), x + S(12), y + (h + gfx::ascent(gfx::small_font())) / 2 - 2, label, lit ? TEXT : MUTED, CARD,
                  w - S(24));
    return x + w + S(10);
}

int ticked_bar(int x, int y, int w) {
    if (g_picked.empty())
        return y;
    const int h = S(52);
    gfx::round_rect(x, y, w, h, S(6), BLUE, 20);
    gfx::round_outline(x, y, w, h, S(6), BLUE, 160);
    uint64_t bytes = 0;
    for (auto &n : g_picked)
        if (const Entry *e = entry_named(n))
            bytes += e->versions[0].size;
    std::string t = g_picked.size() == 1 ? "1 mod selected" : std::to_string(g_picked.size()) + " mods selected";
    if (bytes)
        t += "  /  " + util::human_size(bytes) + " to download";
    gfx::Font &bf = gfx::bold_font(), &sf = gfx::small_font();
    gfx::text_top(bf, x + S(20), y + (h - bf.size) / 2 - 2, t, TEXT);
    const std::string go = "TRIANGLE  INSTALL " + std::to_string(g_picked.size()) + (g_picked.size() == 1 ? " MOD" : " MODS");
    const int gw = ui::hint_width(sf, go) + S(32), cw = ui::hint_width(sf, "CIRCLE  CLEAR") + S(32), bh = S(32);
    ui::button(x + w - S(10) - gw, y + (h - bh) / 2, gw, bh, go, ui::PRIMARY);
    ui::button(x + w - S(18) - gw - cw, y + (h - bh) / 2, cw, bh, "CIRCLE  CLEAR", ui::PLAIN);
    return y + h + S(10);
}

void draw_list(const ui::Page &p) {
    const int x = p.edge, w = p.right - p.edge, tall = S(32);
    int y = p.content_top;
    std::string cats = g_only.empty() && g_hidden.empty() ? "All" : "";
    if (!g_only.empty())
        cats += std::to_string(g_only.size()) + " only";
    if (!g_hidden.empty())
        cats += (cats.empty() ? "" : ", ") + std::to_string(g_hidden.size()) + " hidden";
    const int cw = S(330), sw = S(240);
    int bx = tool_box(x, y, w - cw - sw - S(20), tall, g_search.empty() ? "SQUARE  Search mods" : "SQUARE  " + g_search, !g_search.empty());
    bx = tool_box(bx, y, cw, tall, "TOUCHPAD  Categories: " + cats, !g_only.empty() || !g_hidden.empty());
    tool_box(bx, y, sw, tall, std::string("LEFT/RIGHT  ") + kSortNames[g_sort], false);
    y = ticked_bar(x, y + tall + S(10), w);

    const int box_h = p.foot_y - S(8) - y, rh = S(98), n = (int)g_view.size();
    gfx::round_rect(x, y, w, box_h, S(6), CARD, CARD_A);
    gfx::Font &sf = gfx::small_font();
    if (n == 0) {
        gfx::text_top(sf, x + S(20), y + S(20), g_entries.empty() ? "No mods on Thunderstore yet." : "No mods match your search.", MUTED);
    } else {
        g_visible = std::max(1, box_h / rh);
        g_sel = std::max(0, std::min(g_sel, n - 1));
        const int first = std::max(0, std::min(g_sel - g_visible / 2, n - g_visible));
        std::vector<std::string> urls;
        for (int i = first; i < std::min(n, first + g_visible); i++)
            urls.push_back(g_entries[g_view[i]].icon);
        want_icons(urls);
        for (int i = first; i < std::min(n, first + g_visible); i++)
            draw_row(g_entries[g_view[i]], x + 1, y + (i - first) * rh, w - S(14), i == g_sel);
        ui::scrollbar(x + w - S(8), y + S(4), box_h - S(8), first, g_visible, n);
    }
    gfx::round_outline(x, y, w, box_h, S(6), LINE, LINE_A);
    ui::page_foot(p, n == (int)g_entries.size() ? std::to_string(n) + " mods"
                                                 : std::to_string(n) + " of " + std::to_string(g_entries.size()) + " mods");
}

void panel() {
    gfx::round_rect(80, 150, 1760, 815, S(8), ui::PAGE);
    gfx::round_outline(80, 150, 1760, 815, S(8), LINE, LINE_A);
}

// package_overview(): a box over the list. Icon, name, who made it and the description; what can be done; the README at
// the left and the facts at the right; the tick at the bottom.
void draw_overview() {
    const Entry *e = open_entry();
    if (!e) {
        g_mode = M_LIST;
        return;
    }
    g_ver = std::max(0, std::min(g_ver, (int)e->versions.size() - 1));
    const Version &v = e->versions[g_ver];
    ui::scrim();
    const int W = std::min(S(1080), 1920 - S(80)), H = std::min(S(740), 1080 - 2 * S(60));
    const int x0 = (1920 - W) / 2, y0 = (1080 - H) / 2, pad = S(24), cx = x0 + pad, cw = W - 2 * pad;
    gfx::round_rect(x0, y0, W, H, S(8), ui::PAGE);
    gfx::round_outline(x0, y0, W, H, S(8), LINE, LINE_A);
    gfx::Font &big = gfx::big_font(), &bf = gfx::bold_font(), &sf = gfx::small_font(), &cf = gfx::caption_font();

    const int icon = S(104), tx = cx + icon + S(20), tw = cx + cw - tx;
    want_icons({e->icon});
    draw_icon(e->icon, cx, y0 + pad, icon, ui::PAGE);
    int y = y0 + pad;
    gfx::text_top(big, tx, y, e->title, TEXT, tw);
    y += big.size + S(4);
    gfx::text_top(sf, tx, y, "by " + e->owner, MUTED, tw);
    y += sf.size + S(8);
    if (!e->description.empty())
        y += ui::wrapped_text(sf, tx, y + gfx::ascent(sf), tw, e->description, TEXT, ui::PAGE, sf.size + 4, 2);
    y = std::max(y, y0 + pad + icon) + S(14);

    const int bh = S(34);
    if (is_tool(*e)) {
        gfx::text_top(sf, cx, y + (bh - sf.size) / 2, "A tool, not a game mod: it is for the PC, from its Thunderstore page.", MUTED, cw);
    } else {
        Color ac;
        std::string label = "CROSS  " + action_label(*e, v, ac);
        int w1 = ui::hint_width(sf, label) + S(32);
        ui::button(cx, y, w1, bh, label, ui::PRIMARY);
        if (e->versions.size() > 1) {
            std::string vl = "LEFT/RIGHT  v" + v.number + (g_ver == 0 ? "  (latest)" : "  (" + date10(v.date) + ")");
            ui::button(cx + w1 + S(10), y, ui::hint_width(sf, vl) + S(32), bh, vl, ui::PLAIN);
        }
    }
    y += bh + S(18);

    // the two columns (overview_columns)
    const int gap = S(18), bottom = y0 + H - pad - S(30) - S(12), ch = bottom - y;
    const int dw = std::clamp((int)(cw * 0.32f), S(220), S(320)), rw = cw - dw - gap;
    g_readme_w = rw - S(20);
    int ry = y;
    auto note = [&](const std::string &s, Color c) {
        ry += ui::wrapped_text(sf, cx, ry + gfx::ascent(sf), rw - S(20), s, c, ui::PAGE, sf.size + 4) + S(6);
    };
    if (e->deprecated)
        note("Deprecated: its author no longer supports it.", WARN);
    if (g_rd_loading)
        note("Loading the README...", MUTED);
    else if (g_rd_failed)
        note("Could not load the README. It is on the mod's Thunderstore page.", MUTED);
    else if (g_rl.empty())
        note("This mod has no README.", MUTED);
    const int step = sf.size + 8, n = (int)g_rl.size();
    g_rl_visible = std::max(1, (bottom - ry - (g_rl_cut ? step : 0)) / step);
    g_scroll = std::max(0, std::min(g_scroll, std::max(0, n - g_rl_visible)));
    for (int i = 0; i < g_rl_visible && g_scroll + i < n; i++) {
        const DLine &l = g_rl[g_scroll + i];
        const int ly = ry + i * step;
        switch (l.kind) {
        case 1: gfx::text_top(bf, cx, ly, l.t, TEXT, rw - S(20)); break;
        case 2: gfx::text_top(sf, cx + S(12), ly, l.t, MUTED, rw - S(32)); break;
        case 3: gfx::fill(cx, ly + step / 2, rw - S(20), 1, LINE, LINE_A); break;
        case 4: break;
        default: gfx::text_top(sf, cx, ly, l.t, kBody, rw - S(20));
        }
    }
    if (g_rl_cut && g_scroll + g_rl_visible >= n && n)
        gfx::text_top(sf, cx, ry + std::min(n, g_rl_visible) * step, "The rest is on the mod's Thunderstore page.", MUTED, rw - S(20));
    ui::scrollbar(cx + rw - S(8), y, ch, g_scroll, g_rl_visible, n);

    // facts (begin_overview_details)
    const Color kFacts = {31, 31, 34};
    const int dx = cx + rw + gap;
    gfx::round_rect(dx, y, dw, ch, S(6), kFacts);
    const int fx = dx + S(16), fw = dw - S(32);
    int fy = y + S(14);
    auto fact = [&](const char *name, const std::string &val, Color c = TEXT) {
        if (val.empty() || fy > y + ch - S(40))
            return;
        gfx::text_top(cf, fx, fy, name, MUTED);
        fy += cf.size + S(2);
        fy += ui::wrapped_text(sf, fx, fy + gfx::ascent(sf), fw, val, c, kFacts, sf.size + 4, 3) + S(10);
    };
    fact("VERSION", "v" + v.number);
    auto hv = g_have.find(e->full_name);
    if (hv != g_have.end())
        fact("INSTALLED", hv->second.empty() ? "yes" : "v" + hv->second);
    fact("DOWNLOADS", count_text(e->downloads));
    fact("UPDATED", date10(e->date_updated));
    if (v.size)
        fact("SIZE", util::human_size(v.size));
    std::string cats;
    for (auto &k : e->cats)
        cats += (cats.empty() ? "" : ", ") + k;
    fact("CATEGORIES", cats);
    Color cc;
    const char *ps4 = compat(*e, cc);
    fact("ON PS4", ps4, cc);
    std::string needs;
    for (auto &d : v.deps) {
        std::string f = mods::dep_folder(d);
        needs += (needs.empty() ? "" : ", ") + f + (g_have.count(f) ? " (installed)" : entry_named(f) ? "" : " (not on Thunderstore)");
    }
    fact("NEEDS", needs);
    fact("FOLDER", "mods/" + e->full_name);

    // last row: the tick, CLOSE
    const int by = y0 + H - pad - S(30);
    if (!is_tool(*e)) {
        ui::tick_box(cx, by + (S(30) - ui::TICK) / 2, in(g_picked, e->full_name), false);
        ui::hint_text(sf, cx + ui::TICK + S(12), by + (S(30) + gfx::ascent(sf)) / 2 - 2, "TRIANGLE  Install with the others I tick", TEXT,
                      ui::PAGE);
    }
    const std::string close = "CIRCLE  CLOSE";
    const int clw = ui::hint_width(sf, close) + S(32);
    ui::button(cx + cw - clw, by, clw, S(30), close, ui::PLAIN);
}

void draw_cats() {
    panel();
    gfx::text(gfx::body_font(), 110, 195, "Categories", ACCENT, PANEL);
    ui::hint_text(gfx::small_font(), 110, 228, "CROSS: cycles a category through shown only (+), hidden (-), neutral.", DIM, PANEL);
    const int visible = 13, step = 50;
    int n = (int)g_catlist.size();
    if (n == 0) {
        gfx::text(gfx::body_font(), 110, 300, "No categories.", DIM, PANEL);
        return;
    }
    g_catsel = std::max(0, std::min(g_catsel, n - 1));
    int first = std::max(0, std::min(g_catsel - visible / 2, n - visible));
    for (int i = 0; i < visible && first + i < n; i++) {
        auto &c = g_catlist[first + i];
        bool o = in(g_only, c.first), h = in(g_hidden, c.first), sel = first + i == g_catsel;
        Color bg = sel ? SEL : PANEL;
        int ry = 250 + i * step;
        gfx::rect(110, ry, 1700, step - 4, bg);
        if (sel)
            gfx::rect(110, ry, 6, step - 4, ACCENT);
        gfx::text(gfx::body_font(), 136, ry + 33, std::string(o ? "+  " : h ? "-  " : "    ") + c.first + "   (" +
                  std::to_string(c.second) + ")", o ? OK : h ? BAD : TEXT, bg, 1620);
    }
}

} // namespace

// ---------------------------------------------------------------- public
void init(const Host &host) { g_host = host; }

void enter() {
    if (!g_loaded)
        start_fetch();
}

bool modal() { return g_mode != M_LIST; }
bool can_leave() { return g_mode == M_LIST && g_search.empty() && g_picked.empty(); }

const char *hint() {
    switch (g_mode) {
    case M_DETAIL: return "CROSS  Install      TRIANGLE  Tick      LEFT/RIGHT  Version      UP/DOWN  README      CIRCLE  Close";
    case M_CATS: return "CROSS  Cycle      TRIANGLE  Reset all      CIRCLE  Back";
    default:
        if (!g_loaded)
            return "TRIANGLE  Load the list      L1/R1  Pages      CIRCLE  Back";
        return g_picked.empty()
                   ? "CROSS  Tick      TRIANGLE  Install      OPTIONS  Details      SQUARE  Search      R3  Refresh      CIRCLE  Back"
                   : "CROSS  Tick      TRIANGLE  Install ticked      OPTIONS  Details      SQUARE  Search      CIRCLE  Clear";
    }
}

void draw(const ui::Page &p) {
    bool busy = g_host.busy && g_host.busy();
    if (g_was_busy && !busy)
        reload_installed(); // an install may just have finished
    g_was_busy = busy;
    if (busy)
        return; // the job overlay covers the page; g_entries may be rewritten
    if (!g_have_valid)
        reload_installed();
    if (!g_loaded) {
        ui::hint_text(gfx::small_font(), p.edge, p.content_top + S(20), "Loading mods from Thunderstore failed or has not run: TRIANGLE loads it.",
                      MUTED, ui::PAGE);
        return;
    }
    build_readme();
    if (g_dirty)
        rebuild_view();
    switch (g_mode) {
    case M_DETAIL: draw_list(p); draw_overview(); break;
    case M_CATS: draw_cats(); break;
    default: draw_list(p);
    }
}

void on_button(unsigned b) {
    if (!g_loaded) {
        if (b & (ORBIS_PAD_BUTTON_TRIANGLE | ORBIS_PAD_BUTTON_R3))
            start_fetch();
        return;
    }
    int n = (int)g_view.size();
    switch (g_mode) {
    case M_LIST:
        if (b & ORBIS_PAD_BUTTON_UP) g_sel--;
        if (b & ORBIS_PAD_BUTTON_DOWN) g_sel++;
        if (b & ORBIS_PAD_BUTTON_L2) g_sel -= g_visible;
        if (b & ORBIS_PAD_BUTTON_R2) g_sel += g_visible;
        g_sel = std::max(0, std::min(g_sel, n - 1));
        if (b & (ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_RIGHT)) {
            g_sort = (g_sort + (b & ORBIS_PAD_BUTTON_RIGHT ? 1 : 4)) % 5;
            g_dirty = true;
            g_sel = 0;
        }
        if ((b & ORBIS_PAD_BUTTON_CROSS) && open_entry() && !is_tool(*open_entry())) pick(open_entry()->full_name);
        if (b & ORBIS_PAD_BUTTON_TRIANGLE) install_picked();
        if (b & ORBIS_PAD_BUTTON_OPTIONS) open_detail();
        if (b & ORBIS_PAD_BUTTON_SQUARE) {
            std::string out;
            // Blocks this (UI) thread while the system keyboard is open; main.cpp keeps flipping through ime::set_idle.
            if (ime::prompt("Search mods", g_search, out, 64)) {
                g_search = out;
                g_dirty = true;
                g_sel = 0;
            }
        }
        if (b & ORBIS_PAD_BUTTON_CIRCLE) {
            if (!g_search.empty()) { g_search.clear(); g_dirty = true; g_sel = 0; }
            else g_picked.clear();
        }
        if (b & ORBIS_PAD_BUTTON_TOUCH_PAD) open_cats();
        if (b & ORBIS_PAD_BUTTON_R3) start_fetch();
        break;
    case M_DETAIL: {
        const Entry *e = open_entry();
        if (!e) { g_mode = M_LIST; break; }
        if (b & ORBIS_PAD_BUTTON_LEFT) g_ver = std::max(0, g_ver - 1);
        if (b & ORBIS_PAD_BUTTON_RIGHT) g_ver = std::min((int)e->versions.size() - 1, g_ver + 1);
        if (b & ORBIS_PAD_BUTTON_CROSS) install_open();
        if ((b & ORBIS_PAD_BUTTON_TRIANGLE) && !is_tool(*e)) pick(e->full_name);
        if (b & ORBIS_PAD_BUTTON_UP) g_scroll--;
        if (b & ORBIS_PAD_BUTTON_DOWN) g_scroll++;
        if (b & ORBIS_PAD_BUTTON_L2) g_scroll -= g_rl_visible;
        if (b & ORBIS_PAD_BUTTON_R2) g_scroll += g_rl_visible;
        if (b & ORBIS_PAD_BUTTON_CIRCLE) g_mode = M_LIST;
        break;
    }
    case M_CATS: {
        int m = (int)g_catlist.size();
        if (b & ORBIS_PAD_BUTTON_UP) g_catsel--;
        if (b & ORBIS_PAD_BUTTON_DOWN) g_catsel++;
        g_catsel = std::max(0, std::min(g_catsel, m - 1));
        if ((b & ORBIS_PAD_BUTTON_CROSS) && m) { // neutral -> shown only -> hidden -> neutral
            const std::string &c = g_catlist[g_catsel].first;
            if (in(g_only, c)) {
                g_only.erase(std::find(g_only.begin(), g_only.end(), c));
                g_hidden.push_back(c);
            } else if (in(g_hidden, c)) {
                g_hidden.erase(std::find(g_hidden.begin(), g_hidden.end(), c));
            } else {
                g_only.push_back(c);
            }
            g_dirty = true;
        }
        if (b & ORBIS_PAD_BUTTON_TRIANGLE) { g_only.clear(); g_hidden.clear(); g_dirty = true; }
        if (b & ORBIS_PAD_BUTTON_CIRCLE) { g_mode = M_LIST; g_sel = 0; }
        break;
    }
    }
}

} // namespace browse
