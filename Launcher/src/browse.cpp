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
enum Mode { M_LIST, M_DETAIL, M_README, M_CATS };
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

int g_ver = 0;                   // chosen version of the open package (0 = latest)
std::vector<std::string> g_desc; // wrapped description of the open package
// README
std::mutex g_md_m;
std::string g_md;
bool g_md_ok = false, g_md_want = false;
std::string g_md_title;
struct DLine {
    std::string t;
    int kind; // 0 text, 1 heading, 2 code, 3 rule, 4 gap
};
std::vector<DLine> g_rl;
bool g_rl_cut = false;
int g_scroll = 0;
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

void open_detail() {
    const Entry *e = open_entry();
    if (!e)
        return;
    g_ver = 0;
    g_desc = wrap(gfx::small_font(), e->description.empty() ? "No description." : e->description, 960);
    g_mode = M_DETAIL;
}

void request_readme() {
    const Entry *e = open_entry();
    if (!e || g_host.busy())
        return;
    std::string url = readme::url(e->owner, e->name, e->versions[g_ver].number);
    g_md_title = e->title + " v" + e->versions[g_ver].number;
    g_host.start_job("README", [url](const Progress &p, const Cancel &c) -> std::string {
        std::string err, body, md;
        p("Fetching the README", -1.0f);
        if (!net::init(err) || !net::get(url, &body, "", c, nullptr, err))
            return "README: " + err;
        if (!readme::parse_answer(body, md))
            return "README: unreadable answer.";
        std::lock_guard<std::mutex> l(g_md_m);
        g_md = md;
        g_md_ok = !md.empty();
        g_md_want = true;
        return md.empty() ? "This mod has no README." : "";
    });
}

// UI thread, after the README job: wrap the lines (FreeType is not shared with the job thread).
void build_readme() {
    std::string md;
    {
        std::lock_guard<std::mutex> l(g_md_m);
        if (!g_md_want)
            return;
        g_md_want = false;
        if (!g_md_ok)
            return;
        md.swap(g_md);
    }
    readme::Doc d = readme::lines(md);
    g_rl.clear();
    g_rl_cut = d.cut;
    const int W = 1690;
    for (auto &l : d.lines) {
        switch (l.kind) {
        case readme::Line::Heading: g_rl.push_back({l.text, 1}); break;
        case readme::Line::Code: g_rl.push_back({l.text, 2}); break;
        case readme::Line::Rule: g_rl.push_back({"", 3}); break;
        case readme::Line::Gap: g_rl.push_back({"", 4}); break;
        case readme::Line::Bullet: {
            bool first = true;
            for (auto &w : wrap(gfx::small_font(), l.text, W - 30)) {
                g_rl.push_back({(first ? "-  " : "   ") + w, 0});
                first = false;
            }
            break;
        }
        default:
            for (auto &w : wrap(gfx::small_font(), l.text, W))
                g_rl.push_back({w, 0});
        }
    }
    g_scroll = 0;
    g_mode = M_README;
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
    mods::Package pkg = to_pkg(*e, e->versions[g_ver]);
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

// ---------------------------------------------------------------- drawing
void draw_header(const std::string &extra) {
    std::string cats = g_only.empty() && g_hidden.empty()
                           ? "all"
                           : std::to_string(g_only.size()) + " shown only, " + std::to_string(g_hidden.size()) + " hidden";
    std::string s = "Search: " + (g_search.empty() ? std::string("-") : "\"" + g_search + "\"") + "   Sort: " + kSortNames[g_sort] +
                    "   Categories: " + cats + "   " + std::to_string(g_view.size()) + " mods" + extra;
    gfx::text(gfx::small_font(), 80, 190, s, DIM, BG, 1760);
}

// Default PS4 status of a package from its Thunderstore categories (notes/re/mods_pc_ps4_compat.md). Every
// package is built for the PC's Win32 data: nothing in it loads on PS4 before the plugin's merge converts it.
const char *compat(const Entry &e, Color &c) {
    c = BAD;
    for (auto &k : e.cats)
        if (k == "Plugins" || k == "Tools" || k == "Camera Mods")
            return "PC ONLY";
    c = WARN;
    for (auto &k : e.cats)
        if (k == "Maps")
            return "NOT ON PS4 YET";
    c = DIM;
    return "NEEDS PS4 CONVERSION";
}

// 3 x 3 cards; the selection moves by card, the view by row.
constexpr int kCols = 3, kRowsShown = 3, kCardW = 573, kCardH = 220, kGap = 20;

void draw_card(const Entry &e, int x, int y, bool sel) {
    gfx::Font &sm = gfx::small_font();
    const Version &v = e.versions[0];
    Color bg = sel ? SEL : PANEL;
    ui::tile(x, y, kCardW, kCardH, bg);
    if (sel)
        gfx::rect(x, y, 6, kCardH, ACCENT);
    draw_icon(e.icon, x + 16, y + 16, 96, bg);
    int tx = x + 128, tw = kCardW - 144;
    std::string title = e.title + (e.pinned ? "  [PINNED]" : "") + (e.deprecated ? "  [DEPRECATED]" : "");
    gfx::text(gfx::body_font(), tx, y + 46, title, e.deprecated ? WARN : TEXT, bg, tw);
    gfx::text(sm, tx, y + 76, "by " + e.owner, DIM, bg, tw);

    auto it = g_have.find(e.full_name);
    std::string status;
    Color sc = OK;
    if (it != g_have.end() && !it->second.empty() && compare_versions(v.number, it->second) <= 0) {
        status = "INSTALLED";
    } else if (it != g_have.end()) {
        status = "UPDATE";
        sc = WARN;
    }
    int sw = status.empty() ? 0 : gfx::text_width(sm, status) + 16;
    gfx::text(sm, tx, y + 104, "v" + v.number + "  -  " + util::human_size(v.size) + "  -  " + count_text(e.downloads) + " downloads",
              DIM, bg, tw - sw);
    if (sw)
        gfx::text(sm, x + kCardW - sw, y + 104, status, sc, bg);
    ui::wrapped_text(sm, x + 16, y + 142, kCardW - 32, e.description, TEXT, bg, 26, 2);

    Color bc;
    std::string badge = compat(e, bc);
    int bw = gfx::text_width(sm, badge), cx = x + 16, right = x + kCardW - 32 - bw;
    gfx::text(sm, x + kCardW - 16 - bw, y + 204, badge, bc, bg);
    for (auto &c : e.cats) { // category chips, as many as fit before the badge
        int w = gfx::text_width(sm, c) + 16;
        if (cx + w > right)
            break;
        gfx::rect(cx, y + 182, w, 30, BG);
        gfx::text(sm, cx + 8, y + 204, c, DIM, BG);
        cx += w + 8;
    }
}

void draw_list() {
    draw_header("");
    const int x = 80, y = 215;
    int n = (int)g_view.size();
    if (n == 0) {
        gfx::text(gfx::body_font(), 80, 290, g_entries.empty() ? "Nothing on Thunderstore for ReSkate yet." : "No mod matches.",
                  DIM, BG);
        return;
    }
    g_sel = std::max(0, std::min(g_sel, n - 1));
    int rows = (n + kCols - 1) / kCols;
    int first = std::max(0, std::min(g_sel / kCols - 1, rows - kRowsShown)); // first row shown
    std::vector<std::string> urls;
    for (int i = first * kCols; i < std::min(n, (first + kRowsShown) * kCols); i++)
        urls.push_back(g_entries[g_view[i]].icon);
    want_icons(urls);
    for (int i = first * kCols; i < std::min(n, (first + kRowsShown) * kCols); i++) {
        int r = i / kCols - first, c = i % kCols;
        draw_card(g_entries[g_view[i]], x + c * (kCardW + kGap), y + r * (kCardH + kGap), i == g_sel);
    }
    ui::scrollbar(x + 1760 + 4, y, kRowsShown * (kCardH + kGap) - kGap, first, kRowsShown, rows);
}

void panel() { ui::tile(80, 150, 1760, 840, PANEL); }

void draw_detail() {
    const Entry *e = open_entry();
    if (!e) {
        g_mode = M_LIST;
        return;
    }
    g_ver = std::max(0, std::min(g_ver, (int)e->versions.size() - 1));
    const Version &v = e->versions[g_ver];
    panel();
    want_icons({e->icon});
    draw_icon(e->icon, 110, 180, 160, PANEL);
    gfx::text(gfx::title_font(), 300, 232, e->title, TEXT, PANEL, 1480);
    gfx::text(gfx::body_font(), 300, 278, "by " + e->owner + "   -   " + e->full_name, DIM, PANEL, 1480);
    std::string badges;
    if (e->deprecated) badges += "DEPRECATED: its author no longer supports it.   ";
    if (e->pinned) badges += "PINNED";
    gfx::text(gfx::small_font(), 300, 316, badges, WARN, PANEL, 1480);

    // version selector
    std::string sel = "Version   < v" + v.number + " >   (" + std::to_string(g_ver + 1) + " of " +
                      std::to_string(e->versions.size()) + (g_ver == 0 ? ", latest" : "") + ")   " + date10(v.date) + "   " +
                      util::human_size(v.size);
    gfx::text(gfx::body_font(), 110, 395, sel, TEXT, PANEL, 1000);
    Color ac;
    std::string label = action_label(*e, v, ac);
    gfx::rect(110, 420, 560, 50, SEL); // opaque: sits on the panel
    gfx::rect(110, 420, 6, 50, ac);
    ui::hint_text(gfx::body_font(), 136, 455, "CROSS:  " + label, ac, SEL, 520);

    int y = 520;
    for (size_t i = 0; i < g_desc.size() && i < 7; i++, y += 28)
        gfx::text(gfx::small_font(), 110, y, g_desc[i], TEXT, PANEL, 980);

    // dependencies
    y = std::max(y + 20, 740);
    gfx::text(gfx::body_font(), 110, y, "Dependencies (" + std::to_string(v.deps.size()) + ")", ACCENT, PANEL);
    y += 32;
    if (v.deps.empty())
        gfx::text(gfx::small_font(), 110, y, "None.", DIM, PANEL);
    for (size_t i = 0; i < v.deps.size() && i < 6; i++, y += 28) {
        std::string f = mods::dep_folder(v.deps[i]);
        bool known = false;
        for (auto &p : g_pkgs)
            if (p.full_name == f) { known = true; break; }
        bool have = g_have.count(f) > 0;
        gfx::text(gfx::small_font(), 110, y, v.deps[i], TEXT, PANEL, 700);
        gfx::text(gfx::small_font(), 840, y, have ? "installed" : known ? "will be installed" : "not on Thunderstore (skipped)",
                  have ? OK : known ? DIM : WARN, PANEL);
    }
    if (v.deps.size() > 6)
        gfx::text(gfx::small_font(), 110, y, "... and " + std::to_string(v.deps.size() - 6) + " more", DIM, PANEL);

    // facts
    int fx = 1180, fy = 395;
    auto fact = [&](const char *k, const std::string &val) {
        gfx::text(gfx::small_font(), fx, fy, k, DIM, PANEL);
        gfx::text(gfx::body_font(), fx, fy + 30, val, TEXT, PANEL, 620);
        fy += 66;
    };
    auto hv = g_have.find(e->full_name);
    fact("INSTALLED", hv == g_have.end() ? "no" : hv->second.empty() ? "yes" : "v" + hv->second);
    fact("DOWNLOADS", count_text(e->downloads) + "  (this version " + count_text(v.downloads) + ")");
    fact("LIKES", std::to_string(e->rating));
    fact("UPDATED", date10(e->date_updated) + "   created " + date10(e->date_created));
    std::string cats;
    for (auto &c : e->cats) cats += (cats.empty() ? "" : ", ") + c;
    fact("CATEGORIES", cats.empty() ? "-" : cats);
    fact("FOLDER", std::string("mods/") + e->full_name);
    if (!e->website.empty())
        fact("WEBSITE", e->website);
}

void draw_readme() {
    panel();
    gfx::text(gfx::body_font(), 110, 195, "README   " + g_md_title, ACCENT, PANEL, 1650);
    const int step = 32, visible = 23, x = 110, y0 = 240;
    int n = (int)g_rl.size();
    g_scroll = std::max(0, std::min(g_scroll, std::max(0, n - visible)));
    for (int i = 0; i < visible && g_scroll + i < n; i++) {
        const DLine &l = g_rl[g_scroll + i];
        int y = y0 + i * step;
        switch (l.kind) {
        case 1: gfx::text(gfx::body_font(), x, y, l.t, ACCENT, PANEL, 1690); break;
        case 2: gfx::text(gfx::small_font(), x + 20, y, l.t, OK, PANEL, 1650); break;
        case 3: gfx::rect(x, y - 10, 1690, 2, DIM); break;
        case 4: break;
        default: gfx::text(gfx::small_font(), x, y, l.t, TEXT, PANEL, 1690);
        }
    }
    if (n > visible) {
        int track = visible * step, th = std::max(30, track * visible / n),
            ty = y0 - 24 + (track - th) * g_scroll / std::max(1, n - visible);
        gfx::rect(1818, y0 - 24, 6, track, Color{45, 45, 47});
        gfx::rect(1818, ty, 6, th, ACCENT);
    }
    if (g_rl_cut)
        gfx::text(gfx::small_font(), x, 975, "(README shortened)", DIM, PANEL);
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
bool can_leave() { return g_mode == M_LIST && g_search.empty(); }

const char *hint() {
    switch (g_mode) {
    case M_DETAIL: return "CROSS: install   LEFT/RIGHT: version   SQUARE: README   CIRCLE: back";
    case M_README: return "UP/DOWN: scroll   L2/R2: page   CIRCLE: back";
    case M_CATS: return "CROSS: cycle   TRIANGLE: reset all   CIRCLE: back";
    default:
        return "CROSS: details   SQUARE: search   L1/R1: sort   OPTIONS: categories   TRIANGLE: reload   L2/R2: page   CIRCLE: back";
    }
}

void draw() {
    bool busy = g_host.busy && g_host.busy();
    if (g_was_busy && !busy)
        reload_installed(); // an install may just have finished
    g_was_busy = busy;
    if (busy)
        return; // the job overlay covers the page; g_entries may be rewritten
    if (!g_have_valid)
        reload_installed();
    if (!g_loaded) {
        ui::hint_text(gfx::body_font(), 80, 260, "Press TRIANGLE to load the Thunderstore mod list.", DIM, BG);
        return;
    }
    build_readme();
    if (g_dirty)
        rebuild_view();
    switch (g_mode) {
    case M_DETAIL: draw_detail(); break;
    case M_README: draw_readme(); break;
    case M_CATS: draw_cats(); break;
    default: draw_list();
    }
}

void on_button(unsigned b) {
    if (!g_loaded) {
        if (b & ORBIS_PAD_BUTTON_TRIANGLE)
            start_fetch();
        return;
    }
    int n = (int)g_view.size();
    switch (g_mode) {
    case M_LIST:
        if (b & ORBIS_PAD_BUTTON_UP && g_sel >= kCols) g_sel -= kCols;
        if (b & ORBIS_PAD_BUTTON_DOWN && g_sel / kCols < (n - 1) / kCols) g_sel = std::min(n - 1, g_sel + kCols);
        if (b & ORBIS_PAD_BUTTON_LEFT) g_sel--;
        if (b & ORBIS_PAD_BUTTON_RIGHT) g_sel++;
        if (b & ORBIS_PAD_BUTTON_L2) g_sel -= kCols * kRowsShown;
        if (b & ORBIS_PAD_BUTTON_R2) g_sel += kCols * kRowsShown;
        g_sel = std::max(0, std::min(g_sel, n - 1));
        if (b & ORBIS_PAD_BUTTON_L1) { g_sort = (g_sort + 4) % 5; g_dirty = true; g_sel = 0; }
        if (b & ORBIS_PAD_BUTTON_R1) { g_sort = (g_sort + 1) % 5; g_dirty = true; g_sel = 0; }
        if (b & ORBIS_PAD_BUTTON_CROSS) open_detail();
        if (b & ORBIS_PAD_BUTTON_SQUARE) {
            std::string out;
            // Blocks this (UI) thread while the system keyboard is open; main.cpp keeps flipping through ime::set_idle.
            if (ime::prompt("Search mods", g_search, out, 64)) {
                g_search = out;
                g_dirty = true;
                g_sel = 0;
            }
        }
        if (b & ORBIS_PAD_BUTTON_CIRCLE && !g_search.empty()) { g_search.clear(); g_dirty = true; g_sel = 0; }
        if (b & ORBIS_PAD_BUTTON_OPTIONS) open_cats();
        if (b & ORBIS_PAD_BUTTON_TRIANGLE) start_fetch();
        break;
    case M_DETAIL: {
        const Entry *e = open_entry();
        if (!e) { g_mode = M_LIST; break; }
        if (b & ORBIS_PAD_BUTTON_LEFT) g_ver = std::max(0, g_ver - 1);
        if (b & ORBIS_PAD_BUTTON_RIGHT) g_ver = std::min((int)e->versions.size() - 1, g_ver + 1);
        if (b & ORBIS_PAD_BUTTON_CROSS) install_open();
        if (b & ORBIS_PAD_BUTTON_SQUARE) request_readme();
        if (b & ORBIS_PAD_BUTTON_CIRCLE) g_mode = M_LIST;
        break;
    }
    case M_README:
        if (b & ORBIS_PAD_BUTTON_UP) g_scroll--;
        if (b & ORBIS_PAD_BUTTON_DOWN) g_scroll++;
        if (b & ORBIS_PAD_BUTTON_L2) g_scroll -= 22;
        if (b & ORBIS_PAD_BUTTON_R2) g_scroll += 22;
        if (b & ORBIS_PAD_BUTTON_CIRCLE) g_mode = M_DETAIL;
        break;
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
