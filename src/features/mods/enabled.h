// SPDX-License-Identifier: GPL-3.0-or-later
// C++ only (MMFLAGS): the mods the launcher enabled, for the readers of a mod's own files (music, plugins).
#pragma once
#include <string>
#include <vector>

#ifndef RS_MODS_DIR // a host test points it elsewhere
#define RS_MODS_DIR "/data/OrbiSkate/mods"
#endif

// mods.json (written by the launcher): the enabled mods' folder names, highest priority first, as the merge reads it.
// A name that is hidden or holds a path separator is left out. Throws when mods.json cannot be read.
std::vector<std::string> enabled_mods();
