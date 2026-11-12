// SPDX-License-Identifier: GPL-3.0-or-later
// The OrbiSkate GoldHEN plugin: present, declared in plugins.ini, up to date with the release update channel.
#pragma once
#include "progress.h"
#include <string>

namespace plugin {
bool installed();         // orbiskate.prx exists
bool declared();          // plugins.ini lists it under the game's title ID
bool ensure_declared(std::string &err);
// Reads updates.txt, downloads the .prx it names when it differs from the installed one, checks size and SHA-256.
bool update(const Progress &prog, const Cancel &cancel, std::string &err, std::string &version);
} // namespace plugin
