// SPDX-License-Identifier: GPL-3.0-or-later
#include "mod_order.h"
#include "json.h"
#include "util.h"

#include <algorithm>
#include <stdio.h>
#include <unistd.h>

namespace mod_order {

static std::string fold(std::string s) {
    for (auto &c : s)
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
    return s;
}

bool valid_name(const std::string &n) {
    if (n.empty() || n.size() > 64 || n[0] == '.' || fold(n) == kGenerated)
        return false;
    for (char c : n)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '_' ||
              c == '-' || c == '.'))
            return false;
    return true;
}

std::vector<std::string> folders(const std::string &root) {
    std::vector<std::string> out;
    for (auto &n : util::list_dir(root))
        if (valid_name(n) && util::is_dir(root + "/" + n))
            out.push_back(n);
    std::sort(out.begin(), out.end(), [](const std::string &a, const std::string &b) { return fold(a) < fold(b); });
    return out;
}

// mods.json rows; false when absent or malformed (ReSkate's rules: exactly schema 1 and mods, rows of exactly
// name and enabled, no name twice).
static bool parse(const std::string &root, std::vector<Row> &rows) {
    std::string t;
    Json j;
    if (!util::read_file(root + "/mods.json", t) || t.size() > (1 << 20) || !JsonParser::parse(t, j) ||
        j.type != Json::Obj || j.obj.size() != 2 || j.n("schema") != 1)
        return false;
    const Json *m = j.get("mods");
    if (!m || m->type != Json::Arr)
        return false;
    for (auto &r : m->arr) {
        const Json *name = r.get("name"), *on = r.get("enabled");
        if (r.type != Json::Obj || r.obj.size() != 2 || !name || name->type != Json::Str || !on || on->type != Json::Bool ||
            !valid_name(name->str))
            return false;
        for (auto &k : rows)
            if (fold(k.name) == fold(name->str))
                return false;
        rows.push_back({name->str, on->num != 0});
    }
    return true;
}

// The older files: load_order.txt (one folder a line, highest priority first) and an empty `.disabled` per folder.
static std::vector<Row> legacy(const std::string &root) {
    std::vector<Row> rows;
    std::string t;
    if (util::read_file(root + "/load_order.txt", t)) {
        size_t pos = 0;
        while (pos < t.size()) {
            size_t e = std::min(t.find('\n', pos), t.size());
            std::string l = t.substr(pos, e - pos);
            pos = e + 1;
            while (!l.empty() && (l.back() == '\r' || l.back() == ' '))
                l.pop_back();
            if (valid_name(l) && std::none_of(rows.begin(), rows.end(), [&](const Row &r) { return fold(r.name) == fold(l); }))
                rows.push_back({l, true});
        }
    }
    return rows;
}

std::vector<Row> read(const std::string &root) {
    std::vector<Row> listed;
    bool have = parse(root, listed);
    if (!have)
        listed = legacy(root);
    std::vector<std::string> disk = folders(root);
    std::vector<Row> out;
    for (auto &r : listed) {
        auto it = std::find_if(disk.begin(), disk.end(), [&](const std::string &d) { return fold(d) == fold(r.name); });
        if (it == disk.end())
            continue;
        out.push_back({*it, r.enabled});
        disk.erase(it);
    }
    for (auto &d : disk)
        out.push_back({d, true});
    if (!have) {
        for (auto &r : out)
            if (util::exists(root + "/" + r.name + "/.disabled"))
                r.enabled = false;
        if (util::is_dir(root) && write(root, out)) {
            unlink((root + "/load_order.txt").c_str());
            for (auto &r : out)
                unlink((root + "/" + r.name + "/.disabled").c_str());
        }
    }
    return out;
}

bool write(const std::string &root, const std::vector<Row> &rows) {
    std::string o = "{\n  \"schema\": 1,\n  \"mods\": [";
    for (size_t i = 0; i < rows.size(); i++) {
        if (!valid_name(rows[i].name)) // names go into JSON unescaped
            return false;
        o += std::string(i ? "," : "") + "\n    {\"name\": \"" + rows[i].name + "\", \"enabled\": " +
             (rows[i].enabled ? "true" : "false") + "}";
    }
    o += rows.empty() ? "]\n}\n" : "\n  ]\n}\n";
    util::mkdirs(root);
    std::string target = root + "/mods.json", tmp = target + ".tmp";
    return util::write_file(tmp, o) && rename(tmp.c_str(), target.c_str()) == 0;
}

bool set_enabled(const std::string &root, const std::string &name, bool on) {
    auto rows = read(root);
    for (auto &r : rows)
        if (fold(r.name) == fold(name)) {
            r.enabled = on;
            return write(root, rows);
        }
    return false;
}

} // namespace mod_order
