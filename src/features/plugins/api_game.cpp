// SPDX-License-Identifier: GPL-3.0-or-later
// The plugin API that reaches the game, through OrbiSkate's own features (never a game address here: those are
// behind the features, src/build/ps4-<ver>/). Game thread only, as every binding: plugins_tick runs in client_tick.
#include "features/plugins/host.h"
#include "features/skater/skater_api.h"

namespace plug {
// skater_api.c reads the map each tick ("" outside a level): the name plugin_host.cpp's set_level is given on PC.
std::string current_level() { return rs_skater_map(); }

void install_game(Plugin &, lua_State *) {}
} // namespace plug
