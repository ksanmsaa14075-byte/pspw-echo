// SPDX-License-Identifier: GPL-3.0-or-later
// Music mods: the playlists the enabled mods declare in reskate-music.json, port of ReSkate Engine/Vfs/mod_music.cpp
// (parse_music_playlists) and Extension/Music/local_music_assets.cpp (read_mod_music_playlists). The songs themselves
// come with the mod's game data (the merge); music_ui.c lists a playlist's songs that are registered. Covers
// ("artwork", "song_artwork") are not taken: ReSkate serves them from a loopback HTTP server the PS4 plugin has not.
#include "features/music/music.h"
#include "modmerge/vfs/io.h"
#include "../../../Launcher/src/json.h"
#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

extern "C" void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

namespace {
constexpr const char *kMods = "/data/OrbiSkate/mods";

// ReSkate text_ok: non-empty, at most 255 bytes, no control character.
bool text_ok(const std::string &v) {
    return !v.empty() && v.size() <= 255 && std::none_of(v.begin(), v.end(), [](unsigned char c) { return c < 32 || c == 127; });
}

std::string read_text(const std::string &path) {
    const auto b = mm::read_file(path);
    return {reinterpret_cast<const char *>(b.data()), b.size()};
}

struct Playlist {
    std::string id, name;
    std::vector<std::string> songs;
};

// {"schema":1,"playlists":[{"name":"...","songs":["artist - title", ...]}]}: at most 64 playlists of 1024 songs; a
// song that is not such text is dropped. Throws on a document of another shape, so the caller skips the file.
std::vector<Playlist> parse(const std::string &mod, const std::string &json) {
    Json root;
    if (!JsonParser::parse(json, root) || root.type != Json::Obj) throw std::runtime_error("not JSON");
    const Json *schema = root.get("schema"), *list = root.get("playlists");
    if (!schema || schema->type != Json::Num || schema->num != 1 || !list || list->type != Json::Arr)
        throw std::runtime_error("expected schema 1 with a playlists array");
    std::vector<Playlist> out;
    for (std::size_t i = 0; i < list->arr.size() && i < 64; ++i) {
        const Json &entry = list->arr[i];
        const Json *name = entry.get("name"), *songs = entry.get("songs");
        if (!name || name->type != Json::Str || !text_ok(name->str) || !songs || songs->type != Json::Arr)
            throw std::runtime_error("a playlist needs a name and a songs array");
        Playlist p{"mod:" + mod + ":" + name->str, name->str, {}};
        for (std::size_t s = 0; s < songs->arr.size() && s < 1024; ++s)
            if (songs->arr[s].type == Json::Str && text_ok(songs->arr[s].str)) p.songs.push_back(songs->arr[s].str);
        if (text_ok(p.id)) out.push_back(std::move(p));
    }
    return out;
}

// mods.json (written by the launcher): the enabled mods' folders, highest priority first, as the merge reads it.
std::vector<std::string> enabled_mods() {
    Json root;
    if (!JsonParser::parse(read_text(std::string(kMods) + "/mods.json"), root)) throw std::runtime_error("mods.json is not JSON");
    std::vector<std::string> out;
    if (const Json *mods = root.get("mods"))
        for (const auto &m : mods->arr) {
            const Json *on = m.get("enabled");
            const auto name = m.s("name");
            if ((!on || m.b("enabled")) && !name.empty() && name[0] != '.' && name.find_first_of("/\\") == std::string::npos)
                out.push_back(name);
        }
    return out;
}

std::vector<Playlist> g_lists;
std::vector<std::vector<const char *>> g_songs;
std::vector<ModMusicPlaylist> g_view;

void read_all() {
    std::vector<std::string> mods;
    try {
        mods = enabled_mods();
    } catch (const std::exception &e) {
        rs_log("OrbiSkate: music: mods.json: %.160s, no mod playlists", e.what());
        return;
    }
    for (const auto &mod : mods) {
        const auto path = std::string(kMods) + "/" + mod + "/reskate-music.json";
        if (!mm::file_exists(path)) continue;
        try {
            auto lists = parse(mod, read_text(path));
            rs_log("OrbiSkate: music: mod %s: %zu playlist(s)", mod.c_str(), lists.size());
            std::move(lists.begin(), lists.end(), std::back_inserter(g_lists));
        } catch (const std::exception &e) {
            rs_log("OrbiSkate: music: mod %s: reskate-music.json skipped: %.160s", mod.c_str(), e.what());
        }
    }
    for (const auto &p : g_lists) {
        auto &songs = g_songs.emplace_back();
        for (const auto &s : p.songs) songs.push_back(s.c_str());
    }
    for (std::size_t i = 0; i < g_lists.size(); ++i)
        g_view.push_back({g_lists[i].id.c_str(), g_lists[i].name.c_str(), g_songs[i].data(), static_cast<int>(g_songs[i].size())});
}
} // namespace

// Read once: the launcher changes the mods only while the game is closed.
extern "C" int mod_music_playlists(const ModMusicPlaylist **out) {
    static bool read;
    if (!read) {
        read = true;
        try {
            read_all();
        } catch (...) {
            g_lists.clear(), g_songs.clear(), g_view.clear();
            rs_log("OrbiSkate: music: mod playlists could not be read");
        }
    }
    *out = g_view.data();
    return static_cast<int>(g_view.size());
}
