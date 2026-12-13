// SPDX-License-Identifier: GPL-3.0-or-later
// The mod merge on PS4, a reduced port of ReSkate Engine/Vfs/mod_merge*.cpp. Only EBX edits of assets the PS4 game
// already has come across, with the textures, meshes, Lua and chunks the plugin converts; other PC resources are left
// out (counted in the log). A mod's own superbundle (a map's level) is written whole as a new TOC and registered in
// layout.toc, its references to the game's files taken from the PS4 superbundles. The result is a Patch layer:
// layout.toc, the changed and new superbundle TOCs and one new archive per install chunk, in raw CAS blocks.
#pragma once
#include "modmerge/resource/binary_io.h"
#include <functional>
#include <span>
#include <stdexcept>
#include <string>

namespace mm::vfs {

namespace fb = dingosdk::frostbite;

[[nodiscard]] fb::Sha1 sha1(std::span<const std::byte> bytes);

// `data` is the game's Data folder (layout.toc, Gen4b/), `mods` the folder holding mods.json and the mods, `out` an
// empty folder the patch is written to (layout.toc, Gen4b/...). Returns false when no mod changes anything, with
// nothing written. Throws std::exception on any failure; `out` may then hold part of a patch.
//
// Live merge (`live` = the patch folder the game has mounted, ReSkate live_mods.cpp): the archives grow in `live` from
// their current size, never truncated (the game may hold them open), the changed TOCs go to `out` and layout.toc is not
// written. Throws NeedsRestart, before anything goes to that archive, when the result needs an archive the mounted
// layout.toc does not declare.
struct NeedsRestart : std::runtime_error {
    using std::runtime_error::runtime_error;
};
//
// Boot merge with `reuse` (the last patch, which `version` made): a custom map whose mod, and the game EBX edits and
// scripts it takes from the other mods, read the same as then is moved from it as written (its TOC, the archives only it
// uses, its record under maps/), not made again.
bool merge(const std::string &data, const std::string &mods, const std::string &out, const std::string &live = {},
           const std::string &reuse = {}, const std::string &version = {});

// What decides whether the last merge still holds: the plugin version, mods.json and every mod file's path, size and
// time. Throws when mods.json cannot be read.
[[nodiscard]] std::string stamp(const std::string &mods, const char *version);

// A custom map's loading-screen picture from its mod's own files (ReSkate Studio writes
// ui/reskate/<level>/loadscreen/img_loadscreen_1280_720 into a loadscreen bundle of Win32/globals.toc): the PC texture
// header (180 bytes) and its first mip, linear BC blocks. Both empty when the mod has none. `mod` is the mod's folder,
// `level` the level folder name (the picture named after it wins over another one of the same mod). Throws on a file
// it cannot read.
struct MapPicture {
    std::vector<std::byte> header, pixels;
};
[[nodiscard]] MapPicture map_picture(const std::string &mod, const std::string &level);

// The game's own textures (ReSkate Engine/Vfs/game_textures.cpp GameTextures::read), each of `wanted` handed to `use` in
// turn: its header (180 bytes) and its pixel chunk, the TOC's whole one, else its bundle's part, which starts `offset`
// bytes into the whole (a streamed texture's bundle keeps only its small mips); or what was missing. `toc` is the
// superbundle's file under data/Gen4b ("globals.toc"), `bundle` and `name` lower case, `bundle` with gen4b.
struct GameTextureWanted {
    std::string toc, bundle, name;
};
struct GameTexture {
    std::vector<std::byte> header, pixels;
    std::uint64_t offset{};
};
void game_textures(const std::string &data, std::span<const GameTextureWanted> wanted,
                   const std::function<void(std::size_t, const GameTexture *, const char *error)> &use);

// The game's pictures the plugins' game_image shapes name (ReSkate Extension/UI/Overlay/game_images.cpp), up to the
// loading board, in plugin_ui.h game_images' order: each one read handed to `use`, white, as its alpha only, `width`
// x `height`. One that cannot be read is logged and left out (vfs/ui_images.cpp).
inline constexpr std::size_t ui_image_count = 13;
using UiImageUse = std::function<void(std::size_t, std::span<const std::uint8_t> alpha, std::uint32_t width, std::uint32_t height)>;
void ui_images(const std::string &data, const UiImageUse &use);

} // namespace mm::vfs
