// SPDX-License-Identifier: GPL-3.0-or-later
// Load order and enabled state of the mods in a Mods folder, as ReSkate keeps them (Engine/Vfs/mod_list.cpp):
// <root>/mods.json = {"schema": 1, "mods": [{"name": "<folder>", "enabled": true}, ...]}, highest priority first.
// The plugin's merge reads the same file. Older launchers kept load_order.txt and `.disabled` files: read() turns
// them into mods.json once.
#pragma once
#include <string>
#include <vector>

namespace mod_order {

struct Row {
    std::string name; // folder directly under the Mods folder
    bool enabled = true;
};

// What the merge itself writes (the Patch layer the plugin mounts: /mods/patch/), never a mod.
constexpr char kGenerated[] = "patch";

// ASCII letters, digits, space, '_', '-', '.', not starting with '.', at most 64 chars, not kGenerated.
bool valid_name(const std::string &name);
// Mod folders on disk, sorted case-insensitively.
std::vector<std::string> folders(const std::string &root);
// One row per mod folder: mods.json's rows in order, then unlisted folders (enabled) by name. Rows naming a missing
// folder are dropped. Without mods.json (or with a malformed one) the order comes from load_order.txt and `.disabled`
// files, and mods.json is written, those files removed.
std::vector<Row> read(const std::string &root);
// Replaces mods.json atomically.
bool write(const std::string &root, const std::vector<Row> &rows);
// Switches `name` on or off, every other row as it was.
bool set_enabled(const std::string &root, const std::string &name, bool on);

} // namespace mod_order
