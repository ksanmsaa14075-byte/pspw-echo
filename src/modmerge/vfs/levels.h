// SPDX-License-Identifier: GPL-3.0-or-later
// A map mod's reskate-levels.json, ported from ReSkate Engine/Game/World/custom_level_manifest.cpp: the levels it adds
// to the level selection. The merge writes the levels of the enabled mods to its patch (levels.txt), which the travel
// list reads (src/features/progression/travel.c).
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace mm::vfs {

struct Level {
    std::string asset; // levels/game/<folder>/<name>, as the mod writes it
    std::string name;  // displayName
    std::string start; // the start point when the manifest names exactly one, else empty
    std::string mod;   // the mod folder it comes from (its icon.png is the map's picture), set by the merge
};

// The manifest's levels, or none with `issue` set when it breaks one of ReSkate's rules: a manifest with an error
// gives nothing, so one broken mod cannot add half a map.
std::vector<Level> parse_levels(std::string_view text, std::string &issue);

// The levels of every manifest in priority order: the first to name an asset (ignoring case) keeps it, 256 at most.
void add_levels(std::vector<Level> &all, const std::vector<Level> &more);

// One line per level, "asset\tname\tstart\tmod\n", for the plugin's C side.
std::string levels_text(const std::vector<Level> &all);

} // namespace mm::vfs
