// SPDX-License-Identifier: GPL-3.0-or-later
#include "mod_manager.h"
#include "config.h"
#include "gfx.h"
#include "json.h"
#include "util.h"

#include <algorithm>
#include <dirent.h>
#include <mutex>
#include <set>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <thread>

namespace mod_manager {

static std::string fold(std::string s) {
    for (auto &c : s)
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
    return s;
}

static std::string path(const std::string &folder, const char *file = nullptr) {
    return std::string(MODS_DIR) + "/" + folder + (file ? std::string("/") + file : "");
}

std::string owner_of(const std::string &folder) {
    size_t i = folder.find('-');
    return i == std::string::npos ? "" : folder.substr(0, i);
}

// ---- scan / order ----
static std::vector<std::string> read_order() {
    std::vector<std::string> out;
    std::string t;
    if (!util::read_file(std::string(MODS_DIR) + "/load_order.txt", t))
        return out;
    size_t pos = 0;
    while (pos < t.size()) {
        size_t e = t.find('\n', pos);
        if (e == std::string::npos)
            e = t.size();
        std::string l = t.substr(pos, e - pos);
        while (!l.empty() && (l.back() == '\r' || l.back() == ' '))
            l.pop_back();
        if (!l.empty())
            out.push_back(l);
        pos = e + 1;
    }
    return out;
}

static Mod read_mod(const std::string &folder) {
    Mod m;
    m.folder = folder;
    m.enabled = !util::exists(path(folder, ".disabled"));
    m.title = folder;
    std::string text;
    Json j;
    bool have = util::read_file(path(folder, "manifest.json"), text) && JsonParser::parse(text, j);
    if (!have) // older name of the same information, "version" instead of "version_number"
        have = util::read_file(path(folder, "reskate-mod.json"), text) && JsonParser::parse(text, j);
    if (!have)
        return m;
    m.version = j.s("version_number");
    if (m.version.empty())
        m.version = j.s("version");
    m.description = j.s("description");
    std::string name = j.s("name");
    if (!name.empty()) {
        std::replace(name.begin(), name.end(), '_', ' ');
        m.title = name;
    }
    if (const Json *d = j.get("dependencies"))
        for (auto &x : d->arr) {
            size_t i = x.str.rfind('-'); // Namespace-Name-1.2.3
            m.deps.push_back(i == std::string::npos ? x.str : x.str.substr(0, i));
        }
    return m;
}

std::vector<Mod> scan() {
    std::vector<std::string> folders;
    for (auto &n : util::list_dir(MODS_DIR))
        if (n[0] != '.' && util::is_dir(path(n)))
            folders.push_back(n);
    std::sort(folders.begin(), folders.end());
    std::vector<Mod> out;
    for (auto &o : read_order()) { // listed first, in file order
        auto it = std::find(folders.begin(), folders.end(), o);
        if (it != folders.end()) {
            out.push_back(read_mod(o));
            folders.erase(it);
        }
    }
    for (auto &f : folders)
        out.push_back(read_mod(f));
    return out;
}

bool save_order(const std::vector<Mod> &mods) {
    std::string t;
    for (auto &m : mods)
        t += m.folder + "\n";
    util::mkdirs(MODS_DIR);
    std::string target = std::string(MODS_DIR) + "/load_order.txt", tmp = target + ".tmp";
    return util::write_file(tmp, t) && rename(tmp.c_str(), target.c_str()) == 0;
}

// ---- versions / updates ----
int vercmp(const std::string &a, const std::string &b) {
    unsigned x[3] = {0, 0, 0}, y[3] = {0, 0, 0};
    sscanf(a.c_str(), "%u.%u.%u", &x[0], &x[1], &x[2]);
    sscanf(b.c_str(), "%u.%u.%u", &y[0], &y[1], &y[2]);
    for (int i = 0; i < 3; i++)
        if (x[i] != y[i])
            return x[i] < y[i] ? -1 : 1;
    return 0;
}

const mods::Package *find_package(const std::string &folder, const std::vector<mods::Package> &listing) {
    for (auto &p : listing)
        if (fold(p.full_name) == fold(folder))
            return &p;
    return nullptr;
}

const mods::Package *update_for(const Mod &m, const std::vector<mods::Package> &listing) {
    const mods::Package *p = find_package(m.folder, listing);
    return p && vercmp(p->version, m.version) > 0 ? p : nullptr;
}

// ---- brought-in.json: {"Pack": ["Dep1", ...]} ----
static std::map<std::string, std::vector<std::string>> read_brought() {
    std::map<std::string, std::vector<std::string>> r;
    std::string t;
    Json j;
    if (util::read_file(std::string(MODS_DIR) + "/brought-in.json", t) && JsonParser::parse(t, j))
        for (auto &kv : j.obj)
            for (auto &x : kv.second.arr)
                if (x.type == Json::Str && !x.str.empty())
                    r[kv.first].push_back(x.str);
    return r;
}

static void write_brought(const std::map<std::string, std::vector<std::string>> &m) {
    std::string o = "{";
    bool first = true;
    for (auto &kv : m) {
        o += std::string(first ? "\n" : ",\n") + "  \"" + kv.first + "\": [";
        for (size_t i = 0; i < kv.second.size(); i++)
            o += std::string(i ? ", " : "") + "\"" + kv.second[i] + "\"";
        o += "]";
        first = false;
    }
    o += "\n}\n";
    std::string target = std::string(MODS_DIR) + "/brought-in.json", tmp = target + ".tmp";
    if (util::write_file(tmp, o))
        rename(tmp.c_str(), target.c_str());
}

std::vector<std::string> brought_in(const std::string &pack) {
    for (auto &kv : read_brought())
        if (fold(kv.first) == fold(pack))
            return kv.second;
    return {};
}

bool install(const mods::Package &pkg, const std::vector<mods::Package> &listing, const Progress &prog,
             const Cancel &cancel, std::string &err) {
    std::set<std::string> before;
    for (auto &n : util::list_dir(MODS_DIR))
        before.insert(fold(n));
    if (!mods::install(pkg, listing, prog, cancel, err))
        return false;
    std::vector<std::string> added; // downloaded now: dependencies (theirs too), never the mod itself
    for (auto &n : util::list_dir(MODS_DIR))
        if (n[0] != '.' && util::is_dir(path(n)) && !before.count(fold(n)) && fold(n) != fold(pkg.full_name))
            added.push_back(n);
    if (!added.empty()) {
        auto m = read_brought();
        auto &l = m[pkg.full_name];
        for (auto &a : added)
            if (std::find(l.begin(), l.end(), a) == l.end())
                l.push_back(a);
        write_brought(m);
    }
    // A new mod goes to the end of the load order (lowest priority).
    auto all = scan();
    save_order(all);
    return true;
}

std::vector<std::string> dependents(const std::string &folder, const std::vector<Mod> &installed) {
    std::vector<std::string> out;
    for (auto &m : installed)
        if (fold(m.folder) != fold(folder) &&
            std::any_of(m.deps.begin(), m.deps.end(), [&](const std::string &d) { return fold(d) == fold(folder); }))
            out.push_back(m.folder);
    return out;
}

std::vector<std::string> orphaned_dependencies(const std::vector<std::string> &removing, const std::vector<Mod> &installed) {
    auto is_installed = [&](const std::string &f) {
        return std::any_of(installed.begin(), installed.end(), [&](const Mod &m) { return fold(m.folder) == f; });
    };
    auto gone = [&](const std::string &f) {
        return std::any_of(removing.begin(), removing.end(), [&](const std::string &r) { return fold(r) == f; });
    };
    std::vector<std::string> cand; // folded
    for (auto &pack : removing)
        for (auto &d : brought_in(pack)) {
            std::string f = fold(d);
            if (is_installed(f) && !gone(f) && std::find(cand.begin(), cand.end(), f) == cand.end())
                cand.push_back(f);
        }
    // A dependency a staying mod lists stays, and so what that one lists in turn.
    for (bool changed = true; changed;) {
        changed = false;
        for (auto &m : installed) {
            std::string f = fold(m.folder);
            if (gone(f) || std::find(cand.begin(), cand.end(), f) != cand.end())
                continue;
            for (auto &d : m.deps) {
                auto it = std::find(cand.begin(), cand.end(), fold(d));
                if (it != cand.end()) {
                    cand.erase(it);
                    changed = true;
                }
            }
        }
    }
    std::vector<std::string> out;
    for (auto &m : installed)
        if (std::find(cand.begin(), cand.end(), fold(m.folder)) != cand.end())
            out.push_back(m.folder);
    return out;
}

bool remove_all(const std::vector<std::string> &folders) {
    bool ok = true;
    for (auto &f : folders) {
        if (f.empty() || f[0] == '.' || f.find_first_of("/\\") != std::string::npos)
            continue;
        ok = mods::remove(f) && ok;
    }
    auto m = read_brought();
    bool changed = false;
    for (auto it = m.begin(); it != m.end();) {
        bool g = std::any_of(folders.begin(), folders.end(), [&](const std::string &f) { return fold(f) == fold(it->first); });
        if (g) { it = m.erase(it); changed = true; }
        else ++it;
    }
    if (changed)
        write_brought(m);
    save_order(scan());
    return ok;
}

// ---- conflicts ----
static std::mutex g_cm;
static Conflicts g_conf;
static int g_gen = 0;

static void walk(const std::string &root, const std::string &rel, std::vector<std::string> &out, size_t cap) {
    DIR *d = opendir((rel.empty() ? root : root + "/" + rel).c_str());
    if (!d)
        return;
    while (struct dirent *e = readdir(d)) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || out.size() >= cap)
            continue;
        std::string r = rel.empty() ? e->d_name : rel + "/" + e->d_name;
        bool dir = e->d_type == DT_DIR || (e->d_type == DT_UNKNOWN && util::is_dir(root + "/" + r));
        if (dir)
            walk(root, r, out, cap);
        else
            out.push_back(r);
    }
    closedir(d);
}

static bool metadata_file(const std::string &f) {
    static const char *skip[] = {"manifest.json", "reskate-mod.json", "readme.md", "changelog.md", "icon.png", ".disabled", "license", "license.md", "license.txt"};
    std::string l = fold(f);
    for (auto s : skip)
        if (l == s)
            return true;
    return false;
}

void scan_conflicts(const std::vector<Mod> &ordered) {
    int gen;
    {
        std::lock_guard<std::mutex> l(g_cm);
        gen = ++g_gen;
        g_conf = Conflicts();
    }
    std::vector<std::string> names;
    for (auto &m : ordered)
        if (m.enabled)
            names.push_back(m.folder);
    std::thread([names, gen]() {
        std::map<std::string, std::string> owner; // file -> first (highest priority) mod shipping it
        Conflicts c;
        size_t budget = 200000;
        for (auto &n : names) {
            std::vector<std::string> files;
            walk(path(n), "", files, budget);
            budget -= std::min(budget, files.size());
            for (auto &f : files) {
                if (metadata_file(f))
                    continue;
                auto ins = owner.emplace(fold(f), n);
                if (!ins.second) {
                    c.loses_to[n][ins.first->second]++;
                    c.beats[ins.first->second][n]++;
                }
            }
            { // stop early when a newer scan was asked for
                std::lock_guard<std::mutex> l(g_cm);
                if (gen != g_gen)
                    return;
            }
        }
        c.done = true;
        std::lock_guard<std::mutex> l(g_cm);
        if (gen == g_gen)
            g_conf = c;
    }).detach();
}

Conflicts conflicts() {
    std::lock_guard<std::mutex> l(g_cm);
    return g_conf;
}

// ---- details ----
unsigned long long folder_size(const std::string &folder, bool *capped) {
    std::vector<std::string> files;
    const size_t cap = 30000;
    walk(path(folder), "", files, cap);
    if (capped)
        *capped = files.size() >= cap;
    unsigned long long total = 0;
    for (auto &f : files) {
        struct stat st;
        if (stat(path(folder, f.c_str()).c_str(), &st) == 0)
            total += (unsigned long long)st.st_size;
    }
    return total;
}

// Markdown to plain text lines, wrapped to `width_px` in the small font.
std::vector<std::string> readme_lines(const std::string &folder, int width_px, int max_lines) {
    std::vector<std::string> out;
    std::string t;
    if (!util::read_file(path(folder, "README.md"), t))
        return out;
    if (t.size() > 64 * 1024)
        t.resize(64 * 1024);
    size_t pos = 0;
    bool fence = false;
    while (pos < t.size() && (int)out.size() < max_lines) {
        size_t e = t.find('\n', pos);
        if (e == std::string::npos)
            e = t.size();
        std::string l = t.substr(pos, e - pos);
        pos = e + 1;
        while (!l.empty() && l.back() == '\r')
            l.pop_back();
        if (l.compare(0, 3, "```") == 0) {
            fence = !fence;
            continue;
        }
        if (!fence) {
            // ![alt](url) dropped, [text](url) -> text, <tags> dropped, leading #/>/-/* markers trimmed.
            std::string c;
            for (size_t i = 0; i < l.size(); i++) {
                if (l[i] == '!' && i + 1 < l.size() && l[i + 1] == '[') {
                    size_t rb = l.find("](", i), rp = rb == std::string::npos ? rb : l.find(')', rb);
                    if (rp != std::string::npos) { i = rp; continue; }
                } else if (l[i] == '[') {
                    size_t rb = l.find("](", i), rp = rb == std::string::npos ? rb : l.find(')', rb);
                    if (rp != std::string::npos) { c += l.substr(i + 1, rb - i - 1); i = rp; continue; }
                } else if (l[i] == '<') {
                    size_t g = l.find('>', i);
                    if (g != std::string::npos) { i = g; continue; }
                } else if (l[i] == '*' || l[i] == '`') {
                    continue;
                }
                c += l[i];
            }
            l = c;
            size_t k = 0;
            while (k < l.size() && (l[k] == '#' || l[k] == '>' || l[k] == ' '))
                k++;
            l = l.substr(k);
        }
        if (l.empty()) {
            if (!out.empty() && !out.back().empty())
                out.push_back("");
            continue;
        }
        // Greedy word wrap.
        std::string cur;
        size_t i = 0;
        while (i < l.size() && (int)out.size() < max_lines) {
            size_t sp = l.find(' ', i);
            std::string w = l.substr(i, sp == std::string::npos ? std::string::npos : sp - i);
            i = sp == std::string::npos ? l.size() : sp + 1;
            std::string next = cur.empty() ? w : cur + " " + w;
            if (!cur.empty() && gfx::text_width(gfx::small_font(), next) > width_px) {
                out.push_back(cur);
                cur = w;
            } else {
                cur = next;
            }
        }
        if (!cur.empty() && (int)out.size() < max_lines)
            out.push_back(cur);
    }
    return out;
}

} // namespace mod_manager
