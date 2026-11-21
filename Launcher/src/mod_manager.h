// SPDX-License-Identifier: GPL-3.0-or-later
// Installed-mod semantics (port of ReSkate Launcher/mod_manager.* and the mod list of Engine/Vfs/mod_list.h).
// A mod is a folder MODS_DIR/<Namespace-Name>; MODS_DIR/mods.json keeps the load order and enabled state, as on PC
// (mod_order.h); MODS_DIR/brought-in.json
// remembers which dependencies a mod pack's install downloaded, so uninstalling the pack can offer them.
#pragma once
#include "mods.h"
#include "progress.h"
#include <map>
#include <string>
#include <vector>

namespace mod_manager {

struct Mod {
    std::string folder, version, title, description;
    std::vector<std::string> deps; // dependency folders (Namespace-Name), from manifest.json
    bool enabled = true;
    // What it brings, from the files ReSkate reads (Engine/Vfs/mod_list.cpp describe_mod): a map is
    // reskate-levels.json, game data layout.toc (a map's own is part of the map), a plugin reskate-plugin.json.
    bool levels = false, layout = false, plugin = false;
    std::vector<std::string> contents; // mod_contents(): "Map", "Plugin", "Game data", "Objects", "Music"; empty = nothing
};

// Every mod folder, in load order (highest priority first). Mods missing from mods.json go last.
std::vector<Mod> scan();
bool save_order(const std::vector<Mod> &mods);
// -1 / 0 / 1 for "1.2.3" style versions (missing parts are 0).
int vercmp(const std::string &a, const std::string &b);
// The listing's package when it has a newer version of `m`, else nullptr.
const mods::Package *update_for(const Mod &m, const std::vector<mods::Package> &listing);
const mods::Package *find_package(const std::string &folder, const std::vector<mods::Package> &listing);
std::string owner_of(const std::string &folder); // "Namespace" of Namespace-Name

// mods::install plus the brought-in record: dependencies downloaded for `pkg` that were not installed before.
bool install(const mods::Package &pkg, const std::vector<mods::Package> &listing, const Progress &prog,
             const Cancel &cancel, std::string &err);

std::vector<std::string> brought_in(const std::string &pack);
// Installed mods that nothing stays installed needs, that `removing` brought in (their dependencies' too).
std::vector<std::string> orphaned_dependencies(const std::vector<std::string> &removing, const std::vector<Mod> &installed);
// Installed mods (not in `except`) that list `folder` as a dependency.
std::vector<std::string> dependents(const std::string &folder, const std::vector<Mod> &installed);
// Removes the folders, forgets their brought-in lists and load-order entries.
bool remove_all(const std::vector<std::string> &folders);

// Files two enabled mods both ship: the higher one in load order wins. Computed by a worker thread (scan_conflicts).
struct Conflicts {
    std::map<std::string, std::map<std::string, int>> loses_to; // mod -> winner -> file count
    std::map<std::string, std::map<std::string, int>> beats;    // mod -> loser -> file count
    bool done = false;
};
void scan_conflicts(const std::vector<Mod> &ordered); // async; call conflicts() later
Conflicts conflicts();                                // snapshot; `done` is false while a scan runs or none ran

// Folder size in bytes (capped: stops counting after `max_files`), README.md as plain wrapped text lines.
unsigned long long folder_size(const std::string &folder, bool *capped);
std::vector<std::string> readme_lines(const std::string &folder, int width_px, int max_lines);

} // namespace mod_manager
