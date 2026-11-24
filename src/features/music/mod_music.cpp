// SPDX-License-Identifier: GPL-3.0-or-later
// Music mods: the playlists the enabled mods declare in reskate-music.json, port of ReSkate Engine/Vfs/mod_music.cpp
// (parse_music_playlists) and Extension/Music/local_music_assets.cpp (read_mod_music_playlists). The songs themselves
// come with the mod's game data (the merge); music_ui.c lists a playlist's songs that are registered. Covers
// ("artwork", "song_artwork"): ReSkate serves them from a loopback HTTP server, but the game process cannot listen on
// the PS4, so they are passed as vfs:/sony_data/... links that the game's image loader reads (notes/re/music_covers.md).
#include "features/music/music.h"
#include "features/mods/enabled.h"
#include "modmerge/vfs/io.h"
#include "../../../Launcher/src/json.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

extern "C" void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
extern "C" int sceKernelOpen(const char *path, int flags, int mode);
extern "C" long sceKernelRead(int fd, void *buf, unsigned long size);
extern "C" int sceKernelClose(int fd);

namespace {
// ReSkate text_ok: non-empty, at most 255 bytes, no control character.
bool text_ok(const std::string &v) {
    return !v.empty() && v.size() <= 255 && std::none_of(v.begin(), v.end(), [](unsigned char c) { return c < 32 || c == 127; });
}

// ReSkate music_artwork_path: a mod-relative .png path that cannot leave the mod folder.
bool artwork_path(const std::string &path) {
    if (!text_ok(path) || path.front() == '/' || path.find_first_of("\\:%?#") != std::string::npos || path.size() < 4 ||
        path.compare(path.size() - 4, 4, ".png"))
        return false;
    for (std::size_t start = 0;;) {
        const auto end = path.find('/', start);
        const auto part = path.substr(start, end == std::string::npos ? end : end - start);
        if (part.empty() || part == "." || part == ".." || part.back() == ' ' || part.back() == '.') return false;
        if (end == std::string::npos) return true;
        start = end + 1;
    }
}

// ReSkate png_ok on the file's header: PNG signature, IHDR, 1..2048 x 1..2048. Kernel calls, not stdio (Sony's fclose
// crashed the game under the merge, run.cpp).
bool png_ok(const std::string &file) {
    unsigned char h[24];
    const int fd = sceKernelOpen(file.c_str(), 0, 0);
    if (fd < 0) return false;
    const long n = sceKernelRead(fd, h, sizeof h);
    sceKernelClose(fd);
    static const unsigned char magic[] = {137, 80, 78, 71, 13, 10, 26, 10};
    const auto be = [&](int at) { return std::uint32_t(h[at]) << 24 | std::uint32_t(h[at + 1]) << 16 | h[at + 2] << 8 | h[at + 3]; };
    return n == static_cast<long>(sizeof h) && !std::memcmp(h, magic, 8) && !std::memcmp(h + 12, "IHDR", 4) && be(16) &&
           be(20) && be(16) <= 2048 && be(20) <= 2048;
}

// The game's vfs: image loader opens the VFS path after the scheme; the VFS /sony_data is the real /data. Empty when
// the file is not a PNG the game should be given.
std::string artwork_link(const std::string &mod, const std::string &relative) {
    constexpr char data[] = "/data/";
    const std::string dir = RS_MODS_DIR;
    if (dir.compare(0, sizeof data - 1, data) || !png_ok(dir + "/" + mod + "/" + relative)) return {};
    return "vfs:/sony_data/" + dir.substr(sizeof data - 1) + "/" + mod + "/" + relative;
}

std::string read_text(const std::string &path) {
    const auto b = mm::read_file(path);
    return {reinterpret_cast<const char *>(b.data()), b.size()};
}

struct Playlist {
    std::string id, name, art;                // art: a vfs: link, or empty
    std::vector<std::string> songs, song_art; // song_art[i]: songs[i]'s cover link, or empty
};

// {"schema":1,"playlists":[{"name":"...","artwork":"x.png","songs":["artist - title", ...]}],"song_artwork":{"artist -
// title":"y.png"}}: at most 64 playlists of 1024 songs; a song that is not such text is dropped, and so is a cover with
// a bad path. Throws on a document of another shape, so the caller skips the file.
std::vector<Playlist> parse(const std::string &mod, const std::string &json) {
    Json root;
    if (!JsonParser::parse(json, root) || root.type != Json::Obj) throw std::runtime_error("not JSON");
    const Json *schema = root.get("schema"), *list = root.get("playlists");
    if (!schema || schema->type != Json::Num || schema->num != 1 || !list || list->type != Json::Arr)
        throw std::runtime_error("expected schema 1 with a playlists array");
    std::map<std::string, std::string> covers; // song id -> mod-relative file
    if (const Json *art = root.get("song_artwork"); art && art->type == Json::Obj)
        for (const auto &[id, value] : art->obj) {
            if (covers.size() >= 4096) break;
            if (text_ok(id) && value.type == Json::Str && artwork_path(value.str)) covers.emplace(id, value.str);
        }
    std::vector<Playlist> out;
    for (std::size_t i = 0; i < list->arr.size() && i < 64; ++i) {
        const Json &entry = list->arr[i];
        const Json *name = entry.get("name"), *songs = entry.get("songs");
        if (!name || name->type != Json::Str || !text_ok(name->str) || !songs || songs->type != Json::Arr)
            throw std::runtime_error("a playlist needs a name and a songs array");
        Playlist p{"mod:" + mod + ":" + name->str, name->str, {}, {}, {}};
        if (const Json *art = entry.get("artwork"); art && art->type == Json::Str && artwork_path(art->str))
            p.art = artwork_link(mod, art->str);
        for (std::size_t s = 0; s < songs->arr.size() && s < 1024; ++s)
            if (songs->arr[s].type == Json::Str && text_ok(songs->arr[s].str)) {
                p.songs.push_back(songs->arr[s].str);
                const auto cover = covers.find(p.songs.back());
                p.song_art.push_back(cover == covers.end() ? std::string() : artwork_link(mod, cover->second));
            }
        if (text_ok(p.id)) out.push_back(std::move(p));
    }
    return out;
}

std::vector<Playlist> g_lists;
std::vector<std::vector<const char *>> g_songs, g_song_art;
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
        const auto path = std::string(RS_MODS_DIR "/") + mod + "/reskate-music.json";
        if (!mm::file_exists(path)) continue;
        try {
            auto lists = parse(mod, read_text(path));
            std::size_t covers = 0;
            for (const auto &p : lists)
                covers += !p.art.empty() + std::count_if(p.song_art.begin(), p.song_art.end(), [](const std::string &a) { return !a.empty(); });
            rs_log("OrbiSkate: music: mod %s: %zu playlist(s), %zu cover link(s)", mod.c_str(), lists.size(), covers);
            std::move(lists.begin(), lists.end(), std::back_inserter(g_lists));
        } catch (const std::exception &e) {
            rs_log("OrbiSkate: music: mod %s: reskate-music.json skipped: %.160s", mod.c_str(), e.what());
        }
    }
    for (const auto &p : g_lists) {
        auto &songs = g_songs.emplace_back();
        auto &art = g_song_art.emplace_back();
        for (std::size_t s = 0; s < p.songs.size(); ++s) {
            songs.push_back(p.songs[s].c_str());
            art.push_back(p.song_art[s].empty() ? nullptr : p.song_art[s].c_str());
        }
    }
    for (std::size_t i = 0; i < g_lists.size(); ++i)
        g_view.push_back({g_lists[i].id.c_str(), g_lists[i].name.c_str(), g_lists[i].art.empty() ? nullptr : g_lists[i].art.c_str(),
                          g_songs[i].data(), g_song_art[i].data(), static_cast<int>(g_songs[i].size())});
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
            g_lists.clear(), g_songs.clear(), g_song_art.clear(), g_view.clear();
            rs_log("OrbiSkate: music: mod playlists could not be read");
        }
    }
    *out = g_view.data();
    return static_cast<int>(g_view.size());
}
