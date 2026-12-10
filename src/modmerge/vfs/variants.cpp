// SPDX-License-Identifier: GPL-3.0-or-later
// See variants.h. ReSkate Engine/Vfs/mod_list.cpp read_variants, mod_catalog.cpp variants_inside, lists_bundle,
// read_choices / save_variant and the variant part of the catalogue.
#include "modmerge/vfs/variants.h"
#include "modmerge/vfs/io.h"
#include "../../../Launcher/src/json.h"
#include <algorithm>
#include <filesystem>
#include <map>
#include <mutex>
#include <stdexcept>

namespace fs = std::filesystem;

namespace mm::vfs {
namespace {
constexpr std::size_t kMaxName = 64; // ReSkate maximum_mod_name

std::string lower(std::string s) {
    for (auto &c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

// A variant's (and its folder's) name: letters, digits, '_' and '-', in small letters.
bool variant_name(const std::string &n) {
    return !n.empty() && n.size() <= kMaxName &&
           std::all_of(n.begin(), n.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; });
}

std::string text_of(const std::string &path) {
    const auto b = read_file(path);
    return {reinterpret_cast<const char *>(b.data()), b.size()};
}

// The entry of `dir` named `name` whatever its case (ReSkate's paths are Windows', the console's are not); "" if none.
std::string entry_named(const std::string &dir, const std::string &name) {
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (lower(it->path().filename().string()) == name) return it->path().filename().string();
    return {};
}

// Whether the mod's layout (layout.toc and its Win32 superbundle lists, in the folder the merge takes: the mod's or a
// folder of it holding layout.toc) names one of these bundles.
bool lists_bundle(const std::string &mod, const std::vector<std::string> &bundles) {
    if (bundles.empty()) return false;
    std::string pkg = mod;
    std::error_code ec;
    if (!file_exists(mod + "/layout.toc"))
        for (fs::directory_iterator it(mod, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_directory(ec) && file_exists(it->path().string() + "/layout.toc")) { pkg = it->path().string(); break; }
    std::vector<std::string> lists{pkg + "/layout.toc"};
    if (const auto win32 = entry_named(pkg, "win32"); !win32.empty())
        for (fs::directory_iterator it(pkg + "/" + win32, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_regular_file(ec) && lower(it->path().extension().string()) == ".toc") lists.push_back(it->path().string());
    for (const auto &list : lists) {
        if (!file_exists(list)) continue;
        const auto bytes = lower(text_of(list));
        for (const auto &b : bundles)
            if (bytes.find(b) != std::string::npos) return true;
    }
    return false;
}

std::mutex g_lock;
std::map<std::string, std::string> g_in_play; // lower-case mod -> variant, from the last with_variants

std::map<std::string, std::string> read_choices() {
    std::map<std::string, std::string> out;
    if (!file_exists(RS_VARIANTS_FILE)) return out;
    Json root;
    if (!JsonParser::parse(text_of(RS_VARIANTS_FILE), root) || root.type != Json::Obj) return out; // an unreadable file chooses nothing
    for (const auto &[mod, v] : root.obj)
        if (v.type == Json::Str && variant_name(lower(v.str))) out[lower(mod)] = lower(v.str);
    return out;
}

std::string quoted(const std::string &s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\';
        if (static_cast<unsigned char>(c) >= 0x20) o += c;
    }
    return o + '"';
}
} // namespace

std::optional<Variants> declared_variants(const std::string &mod, std::string *issue) {
    const auto path = mod + "/reskate-plugin.json";
    if (!file_exists(path)) return std::nullopt;
    try {
        Json root;
        if (!JsonParser::parse(text_of(path), root) || root.type != Json::Obj) throw std::runtime_error("not a JSON object");
        const Json *d = root.get("variants");
        if (!d) return std::nullopt;
        if (d->type != Json::Obj || !d->get("folder")) throw std::runtime_error("variants names its folder");
        const auto text = [](const Json &v, std::size_t most, bool name) {
            if (v.type != Json::Str || v.str.empty() || v.str.size() > most)
                throw std::runtime_error("a name is 1 to " + std::to_string(most) + " characters");
            auto out = lower(v.str);
            for (const unsigned char c : out)
                if (name ? !variant_name(std::string(1, static_cast<char>(c))) : c < 0x20 || c > 0x7e || c == '\\')
                    throw std::runtime_error(name ? "a folder or variant name is letters, digits, '_' and '-'"
                                                  : "a bundle name is printable ASCII with / between folders");
            return out;
        };
        const auto list = [&](const char *field, std::size_t most, bool name) {
            std::vector<std::string> out;
            const Json *items = d->get(field);
            if (!items) return out;
            if (items->type != Json::Arr || items->arr.size() > most)
                throw std::runtime_error(std::string(field) + " is a list of at most " + std::to_string(most));
            for (const auto &item : items->arr) out.push_back(text(item, name ? kMaxName : 260, name));
            return out;
        };
        Variants v;
        v.folder = text(*d->get("folder"), kMaxName, true);
        v.order = list("order", 64, true);
        v.displaces = list("displaces", 16, false);
        return v;
    } catch (const std::exception &e) {
        if (issue) *issue = std::string("reskate-plugin.json's variants could not be read (") + e.what() + ")";
        return std::nullopt;
    }
}

std::vector<std::pair<std::string, std::string>> variants_inside(const std::string &mod, const Variants &declared) {
    std::vector<std::pair<std::string, std::string>> found;
    const auto folder = entry_named(mod, declared.folder);
    if (folder.empty()) return found;
    std::error_code ec;
    for (fs::directory_iterator it(mod + "/" + folder, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_directory(ec) || !file_exists(it->path().string() + "/layout.toc")) continue;
        const auto dir = it->path().filename().string();
        if (auto name = lower(dir); variant_name(name)) found.emplace_back(std::move(name), folder + "/" + dir);
    }
    const auto place = [&](const std::string &n) { return std::find(declared.order.begin(), declared.order.end(), n) - declared.order.begin(); };
    std::sort(found.begin(), found.end(), [&](const auto &a, const auto &b) {
        return place(a.first) != place(b.first) ? place(a.first) < place(b.first) : a.first < b.first;
    });
    return found;
}

std::string chosen_variant(const std::string &mod_name) {
    try {
        const auto choices = read_choices();
        const auto found = choices.find(lower(mod_name));
        return found == choices.end() ? std::string{} : found->second;
    } catch (const std::exception &) {
        return {};
    }
}

bool save_variant(const std::string &mod_name, const std::string &variant) {
    const auto name = lower(variant);
    if (mod_name.empty() || !variant_name(name)) return false;
    try {
        auto choices = read_choices(); // its other choices are kept
        choices[lower(mod_name)] = name;
        std::string o = "{";
        for (const auto &[mod, v] : choices) o += (o.size() > 1 ? ",\n  " : "\n  ") + quoted(mod) + ": " + quoted(v);
        o += "\n}\n";
        write_file(RS_VARIANTS_FILE, {reinterpret_cast<const std::byte *>(o.data()), o.size()});
        return true;
    } catch (const std::exception &) {
        return false;
    }
}

std::string variant_in_play(const std::string &mod_name) {
    std::lock_guard lock(g_lock);
    const auto found = g_in_play.find(lower(mod_name));
    return found == g_in_play.end() ? std::string{} : found->second;
}

std::vector<std::string> with_variants(const std::string &mods, std::vector<std::string> enabled) {
    struct Entry {
        std::string name, owner, variant; // owner, variant: empty for a mod of its own
    };
    std::vector<Entry> list;
    std::vector<std::pair<std::string, Variants>> owners;
    for (auto &name : enabled) {
        std::string issue;
        const auto declared = declared_variants(mods + "/" + name, &issue);
        if (!issue.empty()) log("OrbiSkate: modmerge: mod %s: %s", name.c_str(), issue.c_str());
        list.push_back({name, {}, {}});
        if (!declared) continue;
        const auto inside = variants_inside(mods + "/" + name, *declared);
        if (inside.empty()) continue;
        owners.emplace_back(name, *declared);
        for (const auto &[variant, folder] : inside) list.push_back({name + "/" + folder, name, variant});
    }
    std::map<std::string, std::string> in_play;
    for (const auto &[owner, declared] : owners) {
        // Set aside by another mod's variant: its own stay as they are (ReSkate's catalogue skips a disabled owner).
        if (std::none_of(list.begin(), list.end(), [&](const Entry &e) { return e.owner.empty() && e.name == owner; })) continue;
        auto first = list.end();
        for (const auto &want : {chosen_variant(owner), declared.order.empty() ? std::string() : declared.order.front(), std::string()})
            if (first == list.end())
                first = std::find_if(list.begin(), list.end(), [&](const Entry &e) { return e.owner == owner && (want.empty() || e.variant == want); });
        if (first == list.end()) continue;
        std::rotate(list.begin(), first, first + 1);
        in_play[lower(owner)] = list.front().variant;
        log("OrbiSkate: modmerge: variants: %s loads first, so it is the one of %s's in the game", list.front().name.c_str(), owner.c_str());
        for (auto e = list.begin() + 1; e != list.end();) {
            const bool own = e->owner == owner;
            if (!own && !lists_bundle(mods + "/" + e->name, declared.displaces)) {
                ++e;
                continue;
            }
            log("OrbiSkate: modmerge: variants: %s %s and is set aside for this run", e->name.c_str(),
                own ? ("is another of " + owner + "'s").c_str() : "brings what they replace");
            e = list.erase(e);
        }
    }
    {
        std::lock_guard lock(g_lock);
        g_in_play = std::move(in_play);
    }
    std::vector<std::string> out;
    for (auto &e : list) out.push_back(std::move(e.name));
    return out;
}
} // namespace mm::vfs
