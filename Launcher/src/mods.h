// SPDX-License-Identifier: GPL-3.0-or-later
// Mods in /data/OrbiSkate/mods/<Namespace-Name>/, fetched from Thunderstore (thunderstore.io/c/reskate).
// A mod is disabled by an empty `.disabled` file in its folder.
#pragma once
#include "progress.h"
#include <stdint.h>
#include <string>
#include <vector>

namespace mods {

struct Package { // latest version of a Thunderstore package
    std::string full_name; // Namespace-Name, also the install folder
    std::string title, owner, version, description, download_url;
    std::vector<std::string> deps; // Namespace-Name-1.2.3
    uint64_t size = 0, downloads = 0;
};

struct Installed {
    std::string folder, version;
    bool enabled = true;
};

std::vector<Installed> installed();
bool set_enabled(const std::string &folder, bool on);
bool remove(const std::string &folder);

bool fetch_listing(std::vector<Package> &out, const Cancel &cancel, std::string &err);
// Installs `pkg` and the dependencies of it that the listing knows and that are not installed yet.
bool install(const Package &pkg, const std::vector<Package> &listing, const Progress &prog, const Cancel &cancel,
             std::string &err);
// "Namespace-Name-1.2.3" -> "Namespace-Name".
std::string dep_folder(const std::string &dep);
} // namespace mods
