// SPDX-License-Identifier: GPL-3.0-or-later
// Port of ReSkate Engine/Game/World/custom_level_manifest.cpp (see levels.h), with a JSON reader of its own: ReSkate's
// Engine/Core/Json is not ported. World layers are checked and dropped (the PS4 port has no world layer catalog).
#include "modmerge/vfs/levels.h"
#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <stdexcept>

namespace mm::vfs {
namespace {

// The JSON ReSkate's reader accepts within its limits (64 KiB, depth 8). Numbers keep their text: only `schema` is one.
struct Json {
    enum Kind { null, boolean, number, string, array, object } kind{null};
    std::string text;                                  // string, or a number's digits
    std::vector<Json> items;                           // array
    std::vector<std::pair<std::string, Json>> fields;  // object, in file order
    const Json *at(std::string_view key) const {
        for (const auto &[k, v] : fields)
            if (k == key) return &v;
        return nullptr;
    }
};

struct Reader {
    std::string_view s;
    std::size_t at = 0;
    [[noreturn]] void fail(const char *what) { throw std::runtime_error(std::string("JSON: ") + what + " at byte " + std::to_string(at)); }
    void space() {
        while (at < s.size() && (s[at] == ' ' || s[at] == '\t' || s[at] == '\n' || s[at] == '\r')) ++at;
    }
    bool eat(char c) {
        space();
        if (at < s.size() && s[at] == c) return ++at, true;
        return false;
    }
    void utf8(std::string &out, std::uint32_t c) {
        if (c < 0x80) out += static_cast<char>(c);
        else if (c < 0x800) out += static_cast<char>(0xC0 | c >> 6), out += static_cast<char>(0x80 | (c & 0x3F));
        else if (c < 0x10000)
            out += static_cast<char>(0xE0 | c >> 12), out += static_cast<char>(0x80 | (c >> 6 & 0x3F)),
                out += static_cast<char>(0x80 | (c & 0x3F));
        else
            out += static_cast<char>(0xF0 | c >> 18), out += static_cast<char>(0x80 | (c >> 12 & 0x3F)),
                out += static_cast<char>(0x80 | (c >> 6 & 0x3F)), out += static_cast<char>(0x80 | (c & 0x3F));
    }
    std::uint32_t hex4() {
        if (at + 4 > s.size()) fail("short \\u escape");
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = s[at++];
            v = v << 4 | (c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : (fail("bad \\u escape"), 0));
        }
        return v;
    }
    std::string str() {
        if (!eat('"')) fail("string expected");
        std::string out;
        for (;;) {
            if (at >= s.size()) fail("unterminated string");
            const auto c = static_cast<unsigned char>(s[at++]);
            if (c == '"') return out;
            if (c < 0x20) fail("control character in a string");
            if (c != '\\') { out += static_cast<char>(c); continue; }
            if (at >= s.size()) fail("unterminated escape");
            switch (s[at++]) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                std::uint32_t v = hex4();
                if (v >= 0xD800 && v < 0xDC00) {
                    if (at + 2 > s.size() || s[at] != '\\' || s[at + 1] != 'u') fail("lone surrogate");
                    at += 2;
                    const auto low = hex4();
                    if (low < 0xDC00 || low >= 0xE000) fail("lone surrogate");
                    v = 0x10000 + ((v - 0xD800) << 10) + (low - 0xDC00);
                } else if (v >= 0xDC00 && v < 0xE000) fail("lone surrogate");
                utf8(out, v);
                break;
            }
            default: fail("bad escape");
            }
        }
    }
    Json value(int depth) {
        if (depth > 8) fail("nested too deep");
        space();
        if (at >= s.size()) fail("value expected");
        Json v;
        const char c = s[at];
        if (c == '{') {
            ++at;
            v.kind = Json::object;
            std::set<std::string> keys;
            if (eat('}')) return v;
            do {
                auto key = str();
                if (!keys.insert(key).second) fail("duplicate key");
                if (!eat(':')) fail("':' expected");
                v.fields.emplace_back(std::move(key), value(depth + 1));
            } while (eat(','));
            if (!eat('}')) fail("'}' expected");
        } else if (c == '[') {
            ++at;
            v.kind = Json::array;
            if (eat(']')) return v;
            do v.items.push_back(value(depth + 1));
            while (eat(','));
            if (!eat(']')) fail("']' expected");
        } else if (c == '"') {
            v.kind = Json::string;
            v.text = str();
        } else if (s.substr(at, 4) == "true" || s.substr(at, 5) == "false") {
            v.kind = Json::boolean;
            v.text = s[at] == 't' ? "true" : "false";
            at += v.text.size();
        } else if (s.substr(at, 4) == "null") {
            at += 4;
        } else {
            const auto begin = at;
            if (at < s.size() && s[at] == '-') ++at;
            while (at < s.size() && ((s[at] >= '0' && s[at] <= '9') || s[at] == '.' || s[at] == 'e' || s[at] == 'E' || s[at] == '+' || s[at] == '-')) ++at;
            if (at == begin) fail("value expected");
            v.kind = Json::number;
            v.text = std::string(s.substr(begin, at - begin));
        }
        return v;
    }
};

char folded(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }
std::string fold(std::string_view v) {
    std::string r(v);
    for (auto &c : r) c = folded(c);
    return r;
}

bool valid_asset(std::string_view asset) {
    constexpr std::string_view prefix = "levels/game/";
    if (asset.size() <= prefix.size() || asset.size() > 255 || fold(asset) == "levels/game/dingolevel_root/dingolevel_root" ||
        fold(asset.substr(0, prefix.size())) != prefix)
        return false;
    std::size_t segments = 0;
    for (std::size_t begin = prefix.size(); begin <= asset.size();) {
        auto end = asset.find('/', begin);
        if (end == std::string_view::npos) end = asset.size();
        const auto seg = asset.substr(begin, end - begin);
        if (seg.empty() || seg == "." || seg == ".." || !std::all_of(seg.begin(), seg.end(), [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
            }))
            return false;
        ++segments;
        begin = end + 1;
    }
    return segments >= 2;
}

void exact_fields(const Json &o, std::initializer_list<std::string_view> expected, const char *what) {
    if (o.kind != Json::object || o.fields.size() != expected.size()) throw std::runtime_error(std::string(what) + " has unexpected fields");
    for (const auto f : expected)
        if (!o.at(f)) throw std::runtime_error(std::string(what) + " is missing " + std::string(f));
}

std::vector<Level> parse(std::string_view text) {
    if (text.size() > 64 * 1024) throw std::runtime_error("custom-level manifest exceeds 64 KiB");
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3); // a byte-order mark, as ReSkate's reader skips
    Reader r{text};
    const auto root = r.value(1);
    r.space();
    if (r.at != text.size()) r.fail("trailing bytes");
    exact_fields(root, {"schema", "levels"}, "custom-level manifest");
    if (root.at("schema")->kind != Json::number || root.at("schema")->text != "1")
        throw std::runtime_error("custom-level manifest schema must be integer 1");
    const auto &rows = *root.at("levels");
    if (rows.kind != Json::array) throw std::runtime_error("custom-level manifest levels must be an array");
    if (rows.items.size() > 64) throw std::runtime_error("custom-level manifest exceeds 64 levels");
    std::vector<Level> out;
    std::set<std::string> assets;
    for (const auto &row : rows.items) {
        const bool layers = row.kind == Json::object && row.at("worldLayers");
        if (layers) exact_fields(row, {"asset", "displayName", "startPoints", "worldLayers"}, "custom-level row");
        else exact_fields(row, {"asset", "displayName", "startPoints"}, "custom-level row");
        const auto &asset = *row.at("asset"), &name = *row.at("displayName"), &points = *row.at("startPoints");
        if (asset.kind != Json::string || !valid_asset(asset.text))
            throw std::runtime_error("custom-level asset is not a safe levels/game path");
        if (name.kind != Json::string || name.text.empty() || name.text.size() > 96 ||
            std::any_of(name.text.begin(), name.text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; }))
            throw std::runtime_error("custom-level displayName is invalid");
        if (points.kind != Json::array || points.items.size() > 64)
            throw std::runtime_error("custom-level startPoints must be an array of at most 64 names");
        if (!assets.insert(fold(asset.text)).second)
            throw std::runtime_error("custom-level assets must be unique ignoring ASCII case");
        std::set<std::string> seen;
        for (const auto &p : points.items) {
            if (p.kind != Json::string || p.text.empty() || p.text.size() > 127 || !std::all_of(p.text.begin(), p.text.end(), [](char c) {
                    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' || c == '_' ||
                           c == '-' || c == '.' || c == ' ';
                }))
                throw std::runtime_error("custom-level start point name is invalid");
            if (!seen.insert(fold(p.text)).second)
                throw std::runtime_error("custom-level start points must be unique ignoring ASCII case");
        }
        if (layers) {
            const auto &l = *row.at("worldLayers");
            if (l.kind != Json::object || l.fields.size() > 64)
                throw std::runtime_error("custom-level worldLayers must be an object of at most 64 layers");
            for (const auto &[key, mode] : l.fields) {
                if (key.empty() || key.size() > 96 || !std::all_of(key.begin(), key.end(), [](char c) {
                        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
                    }))
                    throw std::runtime_error("custom-level worldLayers key is not a world layer key");
                if (mode.kind != Json::string || (mode.text != "on" && mode.text != "off"))
                    throw std::runtime_error("custom-level worldLayers value must be \"on\" or \"off\"");
            }
        }
        out.push_back({asset.text, name.text, points.items.size() == 1 ? points.items[0].text : std::string()});
    }
    return out;
}

} // namespace

std::vector<Level> parse_levels(std::string_view text, std::string &issue) {
    issue.clear();
    try {
        return parse(text);
    } catch (const std::exception &e) {
        issue = e.what();
        return {};
    }
}

void add_levels(std::vector<Level> &all, const std::vector<Level> &more) {
    for (const auto &l : more) {
        if (all.size() >= 256) return;
        if (std::none_of(all.begin(), all.end(), [&](const Level &a) { return fold(a.asset) == fold(l.asset); })) all.push_back(l);
    }
}

std::string levels_text(const std::vector<Level> &all) {
    std::string s;
    for (const auto &l : all) s += l.asset + "\t" + l.name + "\t" + l.start + "\t" + l.mod + "\n";
    return s;
}

} // namespace mm::vfs
