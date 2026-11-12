// SPDX-License-Identifier: GPL-3.0-or-later
#include "profiles.h"
#include "config.h"
#include "json.h"
#include "util.h"

#include "miniz.h"
#include <algorithm>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace profiles {

static const char kExport[] = "export.r2x", kPrefix[] = "#r2modman";
static const size_t kMaxExport = 1024 * 1024, kMaxPayload = 8 * 1024 * 1024;
static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static std::string fold(std::string_view s) {
    std::string r(s);
    for (auto &c : r)
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
    return r;
}

static bool safe_mod(const std::string &n) {
    return !n.empty() && n[0] != '.' && n.find_first_of("/\\") == std::string::npos && n.find("..") == std::string::npos;
}

static bool semver(const std::string &v) {
    unsigned a, b, c;
    char tail;
    return sscanf(v.c_str(), "%u.%u.%u%c", &a, &b, &c, &tail) == 3;
}

Profile *Store::find(std::string_view name) {
    for (auto &p : list)
        if (fold(p.name) == fold(name))
            return &p;
    return nullptr;
}

std::string Store::free_name(std::string_view wanted) const {
    auto taken = [&](const std::string &n) {
        for (auto &p : list)
            if (fold(p.name) == fold(n))
                return true;
        return false;
    };
    std::string name(wanted);
    for (int i = 2; taken(name); i++) {
        std::string suffix = " (" + std::to_string(i) + ")";
        name = std::string(wanted.substr(0, kMaxName - std::min(kMaxName, suffix.size()))) + suffix;
    }
    return name;
}

static bool bad_char(char ch) {
    unsigned char b = (unsigned char)ch;
    return b < 0x20 || b == 0x7f || strchr("<>:\"/\\|?*", ch);
}

bool valid_name(std::string_view n) {
    if (n.empty() || n.size() > kMaxName || n.front() == ' ' || n.back() == ' ' || n.back() == '.')
        return false;
    return std::none_of(n.begin(), n.end(), bad_char);
}

std::string clean_name(std::string_view n) {
    std::string out;
    for (char ch : n)
        if (!bad_char(ch))
            out += ch;
    while (out.size() > kMaxName) { // never cut a UTF-8 character in half
        do out.pop_back();
        while (!out.empty() && ((unsigned char)out.back() & 0xC0) == 0x80);
    }
    while (!out.empty() && out.front() == ' ')
        out.erase(out.begin());
    while (!out.empty() && (out.back() == ' ' || out.back() == '.'))
        out.pop_back();
    return out.empty() ? std::string("Profile") : out;
}

// ---- profiles.json ----
static std::string jstr(const std::string &s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if ((unsigned char)c < 0x20) o += ' ';
        else o += c;
    }
    return o + "\"";
}

Store load() {
    Store st;
    std::string text;
    Json root;
    if (!util::read_file(std::string(MODS_DIR) + "/profiles.json", text) || !JsonParser::parse(text, root))
        return st;
    const Json *arr = root.get("profiles");
    if (!arr)
        return st;
    for (auto &row : arr->arr) {
        if (st.list.size() >= kMaxProfiles)
            break;
        Profile p;
        p.name = row.s("name");
        if (!valid_name(p.name) || st.find(p.name))
            continue;
        if (const Json *ms = row.get("mods"))
            for (auto &m : ms->arr) {
                ProfileMod pm{m.s("name"), m.s("version"), true};
                if (const Json *e = m.get("enabled"))
                    pm.enabled = !(e->type == Json::Bool && e->num == 0);
                if (safe_mod(pm.name) && p.mods.size() < kMaxMods)
                    p.mods.push_back(pm);
            }
        st.list.push_back(p);
    }
    st.active = root.s("active");
    if (!st.find(st.active))
        st.active.clear();
    st.keep_others = root.b("keep_others");
    return st;
}

bool save(const Store &st) {
    std::string o = "{\n  \"active\": " + jstr(st.active) + ",\n  \"keep_others\": " + (st.keep_others ? "true" : "false") +
                    ",\n  \"profiles\": [";
    for (size_t i = 0; i < st.list.size(); i++) {
        auto &p = st.list[i];
        o += std::string(i ? "," : "") + "\n    {\"name\": " + jstr(p.name) + ", \"mods\": [";
        for (size_t k = 0; k < p.mods.size(); k++)
            o += std::string(k ? "," : "") + "\n      {\"name\": " + jstr(p.mods[k].name) + ", \"version\": " +
                 jstr(p.mods[k].version) + ", \"enabled\": " + (p.mods[k].enabled ? "true" : "false") + "}";
        o += p.mods.empty() ? "]}" : "\n    ]}";
    }
    o += st.list.empty() ? "]\n}\n" : "\n  ]\n}\n";
    util::mkdirs(MODS_DIR);
    std::string target = std::string(MODS_DIR) + "/profiles.json", tmp = target + ".tmp";
    return util::write_file(tmp, o) && rename(tmp.c_str(), target.c_str()) == 0;
}

// ---- apply ----
Applied apply(const Profile &p, const std::vector<ProfileMod> &installed, bool keep_others) {
    Applied r;
    std::vector<std::string> used;
    for (auto &m : p.mods) {
        auto it = std::find_if(installed.begin(), installed.end(), [&](const ProfileMod &i) { return fold(i.name) == fold(m.name); });
        if (it == installed.end()) {
            if (m.enabled)
                r.missing.push_back(m);
            continue;
        }
        if (std::find(used.begin(), used.end(), fold(m.name)) != used.end())
            continue;
        used.push_back(fold(m.name));
        ProfileMod e = *it;
        e.enabled = m.enabled;
        r.order.push_back(e);
    }
    for (auto &i : installed)
        if (std::find(used.begin(), used.end(), fold(i.name)) == used.end()) {
            r.order.push_back(i);
            if (!keep_others)
                r.order.back().enabled = false;
        }
    return r;
}

bool in_use(const Profile &p, const std::vector<ProfileMod> &installed, bool keep_others) {
    Applied a = apply(p, installed, keep_others);
    if (!a.missing.empty())
        return false;
    auto on = [&](const std::vector<ProfileMod> &v) { // names switched on, in order; with keep_others only the profile's own
        std::vector<std::string> out;
        for (auto &m : v) {
            bool own = std::any_of(p.mods.begin(), p.mods.end(), [&](const ProfileMod &x) { return fold(x.name) == fold(m.name); });
            if (m.enabled && (!keep_others || own))
                out.push_back(fold(m.name));
        }
        return out;
    };
    return on(a.order) == on(installed);
}

// ---- r2modman export ----
static std::string trim(std::string s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
        s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
        s.pop_back();
    return s;
}

static std::string scalar(std::string v) {
    v = trim(v);
    if (v.size() >= 2 && (v.front() == '"' || v.front() == '\'') && v.back() == v.front()) {
        char q = v.front();
        std::string in = v.substr(1, v.size() - 2), o;
        for (size_t i = 0; i < in.size(); i++) {
            if (q == '"' && in[i] == '\\' && i + 1 < in.size())
                i++;
            else if (q == '\'' && in[i] == '\'' && i + 1 < in.size() && in[i + 1] == '\'')
                i++;
            o += in[i];
        }
        return o;
    }
    size_t c = v.find(" #");
    return c == std::string::npos ? v : trim(v.substr(0, c));
}

static std::string yq(const std::string &s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\')
            o += '\\';
        o += c;
    }
    return o + "\"";
}

static std::string export_text(const Profile &p) {
    std::string o = "profileName: " + yq(p.name) + "\nmods:";
    if (p.mods.empty())
        return o + " []\n";
    o += "\n";
    for (auto &m : p.mods) {
        unsigned a = 0, b = 0, c = 0;
        if (semver(m.version))
            sscanf(m.version.c_str(), "%u.%u.%u", &a, &b, &c);
        char buf[160];
        snprintf(buf, sizeof buf, "    version:\n      major: %u\n      minor: %u\n      patch: %u\n    enabled: %s\n", a, b, c,
                 m.enabled ? "true" : "false");
        o += "  - name: " + yq(m.name) + "\n" + buf;
    }
    return o;
}

static bool parse_export(const std::string &text, Profile &out, std::string &err) {
    if (text.size() > kMaxExport) {
        err = "The profile is too large to read.";
        return false;
    }
    Profile p;
    bool named = false, listed = false;
    unsigned ver[3] = {0, 0, 0};
    bool have_ver = false;
    auto finish = [&] {
        if (!p.mods.empty() && p.mods.back().version.empty())
            p.mods.back().version = have_ver ? std::to_string(ver[0]) + "." + std::to_string(ver[1]) + "." + std::to_string(ver[2]) : "0.0.0";
    };
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos)
            end = text.size();
        std::string raw = text.substr(at, end - at), line;
        at = end + 1;
        bool top = !raw.empty() && raw[0] != ' ' && raw[0] != '\t' && raw[0] != '-';
        line = trim(raw);
        if (line.empty() || line[0] == '#')
            continue;
        if (line[0] == '-') {
            finish();
            if (p.mods.size() >= kMaxMods) {
                err = "The profile lists more mods than can be read.";
                return false;
            }
            p.mods.emplace_back();
            ver[0] = ver[1] = ver[2] = 0;
            have_ver = false;
            line = trim(line.substr(1));
            if (line.empty())
                continue;
        }
        size_t colon = line.find(':');
        if (colon == std::string::npos)
            continue;
        std::string key = trim(line.substr(0, colon)), val = scalar(line.substr(colon + 1));
        if (top && key == "profileName") {
            p.name = val;
            named = true;
        } else if (top && key == "mods") {
            listed = true;
        } else if (!p.mods.empty()) {
            ProfileMod &m = p.mods.back();
            if (key == "name") m.name = val;
            else if (key == "major") { ver[0] = (unsigned)atoi(val.c_str()); have_ver = true; }
            else if (key == "minor") { ver[1] = (unsigned)atoi(val.c_str()); have_ver = true; }
            else if (key == "patch") { ver[2] = (unsigned)atoi(val.c_str()); have_ver = true; }
            else if (key == "enabled") m.enabled = val != "false";
        }
    }
    finish();
    if (!named || !listed) {
        err = "That is not a mod profile.";
        return false;
    }
    p.name = clean_name(p.name);
    p.mods.erase(std::remove_if(p.mods.begin(), p.mods.end(), [](const ProfileMod &m) { return !safe_mod(m.name); }), p.mods.end());
    out = p;
    return true;
}

// A zip with one stored (uncompressed) file: miniz is built without its writer.
static std::string stored_zip(const std::string &name, const std::string &data) {
    std::string o;
    auto put = [&](uint32_t v, int bytes) {
        for (int i = 0; i < bytes; i++)
            o += (char)((v >> (8 * i)) & 0xff);
    };
    uint32_t crc = (uint32_t)mz_crc32(MZ_CRC32_INIT, (const unsigned char *)data.data(), data.size());
    uint32_t size = (uint32_t)data.size(), len = (uint32_t)name.size(), date = 0x21;
    put(0x04034b50, 4); put(20, 2); put(0, 2); put(0, 2); put(0, 2); put(date, 2);
    put(crc, 4); put(size, 4); put(size, 4); put(len, 2); put(0, 2);
    o += name;
    o += data;
    uint32_t central = (uint32_t)o.size();
    put(0x02014b50, 4); put(20, 2); put(20, 2); put(0, 2); put(0, 2); put(0, 2); put(date, 2);
    put(crc, 4); put(size, 4); put(size, 4); put(len, 2); put(0, 2); put(0, 2); put(0, 2); put(0, 2); put(0, 4); put(0, 4);
    o += name;
    uint32_t csize = (uint32_t)o.size() - central;
    put(0x06054b50, 4); put(0, 2); put(0, 2); put(1, 2); put(1, 2); put(csize, 4); put(central, 4); put(0, 2);
    return o;
}

static bool parse_archive(const std::string &zip, Profile &out, std::string &err) {
    if (zip.compare(0, 2, "PK") != 0) // a bare export.r2x is accepted too
        return parse_export(zip, out, err);
    mz_zip_archive z;
    memset(&z, 0, sizeof z);
    if (!mz_zip_reader_init_mem(&z, zip.data(), zip.size(), 0)) {
        err = "The profile file is not a readable archive.";
        return false;
    }
    int idx = mz_zip_reader_locate_file(&z, kExport, nullptr, 0);
    mz_zip_archive_file_stat st;
    bool ok = idx >= 0 && mz_zip_reader_file_stat(&z, (mz_uint)idx, &st) && !st.m_is_directory && !st.m_is_encrypted;
    std::string text;
    if (!ok) {
        err = "The profile file has no export.r2x in it.";
    } else if (st.m_uncomp_size > kMaxExport) {
        err = "The profile is too large to read.";
        ok = false;
    } else {
        text.resize((size_t)st.m_uncomp_size);
        ok = mz_zip_reader_extract_to_mem(&z, (mz_uint)idx, &text[0], text.size(), 0);
        if (!ok)
            err = "The profile file is damaged.";
    }
    mz_zip_reader_end(&z);
    return ok && parse_export(text, out, err);
}

static std::string b64(const std::string &in) {
    std::string o;
    for (size_t i = 0; i < in.size(); i += 3) {
        auto at = [&](size_t k) { return i + k < in.size() ? (unsigned char)in[i + k] : 0u; };
        unsigned blk = (at(0) << 16) | (at(1) << 8) | at(2);
        o += kB64[(blk >> 18) & 63];
        o += kB64[(blk >> 12) & 63];
        o += i + 1 < in.size() ? kB64[(blk >> 6) & 63] : '=';
        o += i + 2 < in.size() ? kB64[blk & 63] : '=';
    }
    return o;
}

static bool unb64(const std::string &in, std::string &out) {
    unsigned blk = 0;
    int bits = 0;
    out.clear();
    for (char ch : in) {
        if (ch == '=' || ch == '\r' || ch == '\n' || ch == ' ' || ch == '\t')
            continue;
        const char *d = ch ? strchr(kB64, ch) : nullptr;
        if (!d)
            return false;
        blk = (blk << 6) | (unsigned)(d - kB64);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += (char)((blk >> bits) & 0xff);
        }
    }
    return true;
}

const char *create_url() { return "https://thunderstore.io/api/experimental/legacyprofile/create/"; }
std::string get_url(const std::string &code) { return "https://thunderstore.io/api/experimental/legacyprofile/get/" + code + "/"; }

std::string code_payload(const Profile &p) { return std::string(kPrefix) + "\n" + b64(stored_zip(kExport, export_text(p))); }

bool parse_code_payload(const std::string &payload, Profile &out, std::string &err) {
    if (payload.size() > kMaxPayload) {
        err = "The profile is too large to read.";
        return false;
    }
    if (payload.compare(0, sizeof kPrefix - 1, kPrefix) != 0) {
        err = "That code does not lead to a mod profile.";
        return false;
    }
    std::string zip;
    if (!unb64(payload.substr(sizeof kPrefix - 1), zip)) {
        err = "The profile code holds text that is not a profile.";
        return false;
    }
    return parse_archive(zip, out, err);
}

bool parse_created_code(const std::string &json, std::string &code, std::string &err) {
    Json j;
    if (!JsonParser::parse(json, j) || !valid_code(j.s("key"))) {
        err = "Thunderstore answered without a profile code.";
        return false;
    }
    code = j.s("key");
    return true;
}

bool valid_code(std::string_view c) {
    return c.size() >= 8 && c.size() <= 64 && std::all_of(c.begin(), c.end(), [](char ch) { return isxdigit((unsigned char)ch) || ch == '-'; });
}

bool roundtrip_ok() {
    Profile p{"Street maps", {{"Team-Map", "1.2.3", true}, {"Dev-Mod", "0.0.1", false}}}, q;
    std::string err;
    if (!parse_code_payload(code_payload(p), q, err) || q.name != p.name || q.mods.size() != 2)
        return false;
    return q.mods[0].name == "Team-Map" && q.mods[0].version == "1.2.3" && q.mods[0].enabled && q.mods[1].version == "0.0.1" && !q.mods[1].enabled;
}

} // namespace profiles
