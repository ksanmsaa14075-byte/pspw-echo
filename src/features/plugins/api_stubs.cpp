// SPDX-License-Identifier: GPL-3.0-or-later
// Every function of ReSkate's plugin API (Extension/Plugins/plugin_api*.cpp add_functions), so that a plugin written
// for ReSkate loads on OrbiSkate: one OrbiSkate has not bound (the modules after this one replace them) says once that
// it is not in OrbiSkate and returns nil and why, instead of Lua's "attempt to call a nil value". Root functions
// other than log and on: emit, expose, on_plugin, require_plugin, spatialize_music.
#include "features/plugins/host.h"
#include <algorithm>
#include <string>

namespace plug {
namespace {
constexpr std::pair<const char *, const char *> kNames[] = {
    {"", "emit expose on_plugin require_plugin spatialize_music"},
    {"ai", "clear count spawn"},
    {"animation", "edit forget game_clips info joints mirror pause play playing preload record recorded replace sample save seek stop time trick trim"},
    {"audio", "play play_ui playing preload set stop"},
    {"board", "bones clear clear_parameter fit hide motion mount parameter_scopes parameters park scale set set_parameter toss"},
    {"camera", "cycle follow free get held look pad_flight release set"},
    {"capture", "compare discard kept save start state stop"},
    {"chat", "command notice send"},
    {"console", "command print"},
    {"effects", "clear decal load move opacity particle release state stop"},
    {"entities", "blueprints bounds clear piece piece_ready piece_remove ready remove set status"},
    {"files", "copy hash info list move read recycle remove reveal touch unzip write"},
    {"hash", "crc32 sha256"},
    {"http", "cancel progress request"},
    {"hud", "corner hide score_line"},
    {"input", "allowed bind capture cursor flight focus game_buttons game_keys gamepad hide joystick joysticks key mouse pad_bits text wheel write"},
    {"json", "decode encode"},
    {"marker", "events"},
    {"menu", "favorites game grid grid_mark grid_show page panel state"},
    {"mods", "content installed item_origins list read_content"},
    {"music", "current game game_next next pause play previous"},
    {"net", "send"},
    {"objects", "catalog contact list motion move physics place pose remove velocity"},
    {"outfit", "board clear find on_top on_top_state set slots stand_ins status title worn"},
    {"package", "choose list read read_json variants"},
    {"physics", "acknowledge competition create find limits prepare probe_batch read receipt release stock_ready submit tune tuning"},
    {"picture", "make size text_width"},
    {"progression", "get"},
    {"room", "leave open place pose show state turn"},
    {"score", "current"},
    {"screen", "look shader slap"},
    {"server", "ban card hide kick move park_remove park_spawn parks poll poll_close say tell unban unhide"},
    {"session", "active hidden hide hide_items host is_dedicated joint me nametags outfit place players raycast skaters spectate tag touch touching world"},
    {"settings", "game gameplay hold_gameplay names set"},
    {"skater", "animation_values bone_cam boost carry copy copy_shown cruise flip_speed flip_state fly frame freeze get goofy hand heading held hide hold joint movement noclip on_ground pose pose_others position push push_reset push_wait rail_target reach read_pose select_rail_target set_animation_value set_velocity shape_launch skydive speed state surface_sound telemetry teleport wipeout xray"},
    {"storage", "add get keys set"},
    {"strings", "exists hash set set_case_rules set_many"},
    {"throwdowns", "cancel host hosting mode remove_mode state ui"},
    {"throwdowns.flag", "begin leave state"},
    {"time", "slow speed"},
    {"trainer", "back hold_preset set_point"},
    {"travel", "go levels load locations"},
    {"tricks", "feed gesture label record_as"},
    {"ui", "close close_dialog dialog open screen symbol toast values"},
    {"vehicles", "take"},
    {"viewmodel", "bone hide info load play show state stop unload"},
    {"voice", "set_volume"},
    {"world", "controls controls_text map pick probe raycast set_atmosphere set_control set_park set_time shader shader_anchor shader_clock shader_cost shader_data time"},
    {"zip", "entries list"},
};

int stub(lua_State *L) { return unavailable(L, lua_tostring(L, lua_upvalueindex(1))); }

} // namespace

// reskate[table] ("a.b" for one nested) pushed, made when missing: how many tables were pushed.
int open_table(lua_State *L, const std::string &table) {
    int opened = 0;
    for (std::size_t start = 0; start < table.size(); ++opened) {
        const auto end = std::min(table.find('.', start), table.size());
        const auto name = table.substr(start, end - start);
        lua_getfield(L, -1, name.c_str());
        if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            lua_newtable(L);
            lua_pushvalue(L, -1);
            lua_setfield(L, -3, name.c_str());
        }
        start = end + 1;
    }
    return opened;
}

void install_stubs(lua_State *L) {
    for (const auto &[table, names] : kNames) {
        const int opened = open_table(L, table);
        const std::string list = names;
        for (std::size_t start = 0; start < list.size();) {
            const auto end = std::min(list.find(' ', start), list.size());
            const auto name = list.substr(start, end - start);
            const auto full = "reskate." + (*table ? std::string(table) + "." : std::string()) + name;
            lua_pushlstring(L, full.data(), full.size());
            lua_pushcclosure(L, stub, full.c_str(), 1);
            lua_setfield(L, -2, name.c_str());
            start = end + 1;
        }
        lua_pop(L, opened);
    }
}
} // namespace plug
