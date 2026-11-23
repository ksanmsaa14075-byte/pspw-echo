// SPDX-License-Identifier: GPL-3.0-or-later
// The mod merge on PS4, a reduced port of ReSkate Engine/Vfs/mod_merge*.cpp. Only EBX edits of assets the PS4 game
// already has come across, with the textures, meshes, Lua and chunks the plugin converts; other PC resources are left
// out (counted in the log). A mod's own superbundle (a map's level) is written whole as a new TOC and registered in
// layout.toc, its references to the game's files taken from the PS4 superbundles. The result is a Patch layer:
// layout.toc, the changed and new superbundle TOCs and one new archive per install chunk, in raw CAS blocks.
#pragma once
#include "modmerge/resource/binary_io.h"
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
bool merge(const std::string &data, const std::string &mods, const std::string &out, const std::string &live = {});

// What decides whether the last merge still holds: the plugin version, mods.json and every mod file's path, size and
// time. Throws when mods.json cannot be read.
[[nodiscard]] std::string stamp(const std::string &mods, const char *version);

// A music mod (reskate-music.json beside game data): its sounds stay PC data the PS4 cannot read, and the game crashed
// in BAM on their missing resources (2026-11-23). The merge leaves its game data out; the music player may still read it.
// ponytail: told by the file, not by the sound resources; a mod with music and other game data loses both.
[[nodiscard]] bool music_mod(const std::string &dir);

} // namespace mm::vfs
