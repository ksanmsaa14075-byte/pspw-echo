// SPDX-License-Identifier: GPL-3.0-or-later
#include "features/mods/enabled.h"
#include "modmerge/vfs/io.h"
#include "../../../Launcher/src/json.h"
#include <stdexcept>

std::vector<std::string> enabled_mods() {
    const auto bytes = mm::read_file(RS_MODS_DIR "/mods.json");
    Json root;
    if (!JsonParser::parse(std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size()), root))
        throw std::runtime_error("mods.json is not JSON");
    std::vector<std::string> out;
    if (const Json *mods = root.get("mods"))
        for (const auto &m : mods->arr) {
            const auto name = m.s("name");
            if ((!m.get("enabled") || m.b("enabled")) && !name.empty() && name[0] != '.' &&
                name.find_first_of("/\\") == std::string::npos)
                out.push_back(name);
        }
    return out;
}
