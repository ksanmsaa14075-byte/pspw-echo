// SPDX-License-Identifier: GPL-3.0-or-later
// The plugin API that reaches the game, through OrbiSkate's own features (never a game address here: those are
// behind the features, src/build/ps4-<ver>/). Game thread only, as every binding: plugins_tick runs in client_tick.
// What ReSkate does and OrbiSkate's features cannot (yet) stays api_stubs.cpp's "not in OrbiSkate".
#include "features/plugins/host.h"
extern "C" {
#include "core/config.h"
void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include "features/console/console.h"
#include "features/online/chat.h"
#include "features/online/online.h"
#include "features/skater/score_hud.h"
#include "features/skater/skater_api.h"
#include "features/world/time_of_day.h"
#include "plugin/notify.h"
}
#include <algorithm>
#include <cmath>
#include <iterator>

namespace plug {
namespace {
// The local skater sampled once a tick (game_tick): ReSkate's SkaterState. Its speed is the change of position between
// two ticks; airborne is the physics state the no_bail hook saw (200/201), false without that hook.
struct Skater {
    bool have = false, airborne = false;
    float at[3]{}, heading = 0, speed = 0, vertical = 0;
    double ms = 0, air_from = 0;
} g_skater;

constexpr double kTeleportedSpeed = 150; // m/s between two ticks: a teleport or a respawn, not a speed
} // namespace (within is api_camera.cpp's too)

// plugin_api_world.cpp within: at most `count` calls of `kind` in `window` ms.
bool within(Plugin &p, const char *kind, std::size_t count, double window) {
    auto &times = p.recent[kind];
    const double now = now_ms();
    std::erase_if(times, [&](double at) { return now - at >= window; });
    if (times.size() >= count) return false;
    times.push_back(now);
    return true;
}

namespace {

// ReSkate checked_text: a string argument of at most `most` bytes.
std::string text_arg(lua_State *L, int index, std::size_t most, const char *what) {
    std::size_t length = 0;
    const char *text = luaL_checklstring(L, index, &length);
    if (length > most) luaL_error(L, "%s is at most %d characters", what, static_cast<int>(most));
    return {text, length};
}

// --- skater (plugin_api.cpp skater_*, plugin_api_world.cpp noclip / boost) -------------------------------------------
const Skater *skater(lua_State *L, const char *what) {
    need(L, plugin_of(L), "skater.read", what);
    return g_skater.have ? &g_skater : nullptr;
}

int api_skater_get(lua_State *L) {
    const auto *s = skater(L, "reskate.skater.get");
    if (!s) {
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, 0, 6);
    push_vector(L, s->at);
    lua_setfield(L, -2, "position");
    lua_pushnumber(L, s->heading);
    lua_setfield(L, -2, "heading");
    lua_pushnumber(L, s->speed);
    lua_setfield(L, -2, "speed");
    lua_pushnumber(L, s->vertical);
    lua_setfield(L, -2, "vertical_speed");
    lua_pushboolean(L, s->airborne);
    lua_setfield(L, -2, "airborne");
    lua_pushnumber(L, s->airborne ? (s->ms - s->air_from) / 1000 : 0);
    lua_setfield(L, -2, "air_time");
    return 1; // right and switch: ReSkate leaves them out when it does not know them, as here
}

int api_skater_position(lua_State *L) {
    const auto *s = skater(L, "reskate.skater.position");
    if (s) push_vector(L, s->at);
    else lua_pushnil(L);
    return 1;
}

int api_skater_heading(lua_State *L) {
    const auto *s = skater(L, "reskate.skater.heading");
    if (s) lua_pushnumber(L, s->heading);
    else lua_pushnil(L);
    return 1;
}

int api_skater_speed(lua_State *L) {
    const auto *s = skater(L, "reskate.skater.speed");
    if (s) lua_pushnumber(L, s->speed);
    else lua_pushnil(L);
    return 1;
}

int api_skater_on_ground(lua_State *L) {
    const auto *s = skater(L, "reskate.skater.on_ground");
    if (s) lua_pushboolean(L, !s->airborne);
    else lua_pushnil(L);
    return 1;
}

// teleport(position, heading?, {on_board = bool}?): true when queued; false and why. Twice a second at most.
int api_skater_teleport(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "skater.teleport", "reskate.skater.teleport");
    float at[3];
    position_of(L, 1, "the teleport's position", at);
    bool keep = lua_isnoneornil(L, 2);
    float heading = 0;
    if (!keep) {
        const double given = luaL_checknumber(L, 2);
        if (!std::isfinite(given)) luaL_argerror(L, 2, "the heading must be a finite number of radians");
        heading = static_cast<float>(std::remainder(given, 2 * 3.14159265358979323846));
    }
    if (!lua_isnoneornil(L, 3)) {
        luaL_checktype(L, 3, LUA_TTABLE);
        lua_pushnil(L);
        while (lua_next(L, 3)) {
            std::size_t size = 0;
            const char *key = lua_type(L, -2) == LUA_TSTRING ? lua_tolstring(L, -2, &size) : nullptr;
            if (!key || std::string_view(key, size) != "on_board") luaL_argerror(L, 3, "the only teleport option is on_board");
            if (lua_type(L, -1) != LUA_TBOOLEAN) luaL_argerror(L, 3, "on_board must be a boolean");
            lua_pop(L, 1);
        }
        if (p.told.insert("teleport on_board").second)
            say(p, "warn: ", "reskate.skater.teleport's on_board is not in OrbiSkate (PS4): the board stays as it is");
    }
    if (!within(p, "teleport", 2, 1000)) return result(L, "asked more than twice in a second");
    if (!rs_skater_teleport_ready() || !g_skater.have) return result(L, "teleporting is unavailable now (no skater, or a load)");
    const int queued = keep ? rs_skater_teleport(at[0], at[1], at[2]) : rs_skater_teleport_heading(at[0], at[1], at[2], heading);
    return result(L, queued ? "" : "teleporting is unavailable now (a teleport is under way)");
}

bool control(lua_State *L, Plugin &p, const char *what) {
    need(L, p, "skater.control", what);
    return within(p, "control", 20, 1000);
}

int api_skater_noclip(lua_State *L) {
    auto &p = plugin_of(L);
    if (!control(L, p, "reskate.skater.noclip")) return result(L, "asked more than 20 times in a second");
    if (!rs_skater_noclip_ready()) return result(L, "noclip is unavailable (its hooks are off)");
    rs_skater_set_noclip(lua_toboolean(L, 1));
    return result(L, "");
}

// ReSkate's three boosts; OrbiSkate's boosts act on the skater off the board, with the SKATER page's strengths.
int api_skater_boost(lua_State *L) {
    auto &p = plugin_of(L);
    const std::string kind = luaL_checkstring(L, 1);
    if (kind != "forward" && kind != "up" && kind != "offboard") luaL_argerror(L, 1, "a boost is \"forward\", \"up\" or \"offboard\"");
    if (!control(L, p, "reskate.skater.boost")) return result(L, "asked more than 20 times in a second");
    if (!g_skater.have) return result(L, "no skater");
    if (kind == "up") rs_skater_boost_now(0.0f, cfg_value("boost_up", 8.0f));
    else rs_skater_boost_now(cfg_value("boost_forward", 15.0f), 0.0f);
    return result(L, "");
}

// --- hud, time (plugin_api_world.cpp) ---------------------------------------------------------------------------------
// ponytail: one switch for every plugin (ReSkate keeps who hid it); the HUD stays hidden after the plugin stops.
int api_hud_hide(lua_State *L) {
    need(L, plugin_of(L), "hud", "reskate.hud.hide");
    if (rs_skater_hud_ready()) rs_skater_set_hud_hidden(lua_toboolean(L, 1));
    return 0;
}

int api_time_slow(lua_State *L) {
    need(L, plugin_of(L), "game.speed", "reskate.time.slow");
    const double speed = luaL_optnumber(L, 1, 1.0);
    if (!(speed >= 0.05 && speed <= 1)) luaL_argerror(L, 1, "a game speed is 0.05 to 1");
    if (online_slot() >= 0) return result(L, "single player only");
    if (speed < 0.1) return result(L, "OrbiSkate's slowest game speed is 0.1");
    rs_skater_set_game_speed(static_cast<float>(speed));
    return result(L, "");
}

int api_time_speed(lua_State *L) {
    need(L, plugin_of(L), "game.speed", "reskate.time.speed");
    lua_pushnumber(L, rs_skater_game_speed());
    return 1;
}

// --- world time (plugin_api_world.cpp set_time / time_now; the indexes are the map's tod_<n> layers, as OrbiSkate's) ---
constexpr const char *kTimes[] = {"default", "morning", "noon", "afternoon", "evening", "night", "weatherday", "weathernight"};

int api_world_time(lua_State *L) {
    need(L, plugin_of(L), "world.environment", "reskate.world.time");
    const int now = rs_time_of_day();
    if (current_level().empty() || now < 0 || now >= static_cast<int>(std::size(kTimes))) lua_pushnil(L);
    else lua_pushstring(L, kTimes[now]);
    return 1;
}

int api_world_set_time(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "world.environment", "reskate.world's environment");
    const auto wanted = text_arg(L, 1, 20, "a time of day");
    if (!within(p, "environment", 4, 1000)) return result(L, "more than 4 changes in a second");
    const auto found = std::find_if(std::begin(kTimes), std::end(kTimes), [&](const char *t) { return wanted == t; });
    if (found == std::end(kTimes)) return result(L, "a time of day is default, morning, noon, afternoon, evening, night, weatherday or weathernight");
    if (current_level().empty()) return result(L, "no map is loaded");
    if (!rs_time_of_day_available()) return result(L, "this map has no time of day");
    rs_time_of_day_set(static_cast<int>(found - std::begin(kTimes)));
    return result(L, "");
}

// --- ui, console, chat (plugin_api_ui.cpp toast, plugin_api.cpp console_print, plugin_api_world.cpp chat_*) -----------
// A system notification, three in 5 s; the level is only checked (the notification has no colour).
int api_ui_toast(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "overlay", "reskate.ui.toast");
    const auto message = text_arg(L, 1, 200, "a toast");
    const std::string level = luaL_optstring(L, 2, "info");
    if (level != "info" && level != "warn" && level != "error") luaL_argerror(L, 2, "the level is \"info\", \"warn\" or \"error\"");
    const bool shown = within(p, "toast", 3, 5000);
    if (shown) rs_notify((p.id + ": " + message).c_str());
    lua_pushboolean(L, shown);
    return 1;
}

int api_console_print(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "console", "reskate.console.print");
    console_print((p.id + ": " + text_of(L, 1)).c_str());
    return 0;
}

// plugin_api.cpp command, plugin_host.cpp claim_command: 1 to 3 lowercase words a console line can start with; the
// function gets the line's other words as a table (plugins_console). The help and the subcommands are not shown.
std::map<std::string, Plugin *> g_commands; // a Plugin outlives its VM: g_plugins never frees one

int api_console_command(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "console", "reskate.console.command");
    std::size_t length = 0;
    const char *text = luaL_checklstring(L, 1, &length);
    luaL_checkstring(L, 2);
    luaL_checktype(L, 3, LUA_TFUNCTION);
    const std::string name(text, length);
    bool valid = !name.empty() && name.size() <= 48 && name.front() != ' ' && name.back() != ' ' &&
                 name.find("  ") == std::string::npos && std::count(name.begin(), name.end(), ' ') < 3;
    for (const char c : name) valid = valid && ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == ' ');
    if (!valid) luaL_error(L, "\"%s\" is not a command name: 1 to 3 lowercase words of a-z, 0-9, _ and -", name.c_str());
    const auto first = name.substr(0, name.find(' '));
    if (first == "plugin" || console_builtin(first.c_str()))
        luaL_error(L, "OrbiSkate has a console command \"%s\": pick another name", first.c_str());
    if (p.commands.contains(name)) luaL_error(L, "the command \"%s\" is registered already", name.c_str());
    if (p.commands.size() >= 64) luaL_error(L, "more than 64 commands");
    for (const auto &[taken, owner] : g_commands)
        if (owner != &p && owner->running && (taken == name || name.starts_with(taken + " ") || taken.starts_with(name + " ")))
            luaL_error(L, "the plugin %s has the console command \"%s\"", owner->id.c_str(), taken.c_str());
    lua_pushvalue(L, 3);
    p.commands[name] = lua_ref(L, -1);
    lua_pop(L, 1);
    g_commands[name] = &p;
    return 0;
}

int api_chat_send(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "chat.send", "reskate.chat.send");
    const auto text = text_arg(L, 1, 200, "a chat line");
    if (text.empty() || text.front() == '/') luaL_argerror(L, 1, "a chat line, not empty and not a / command");
    if (text.size() > RS_CHAT_TEXT) return result(L, "a chat line is at most 64 characters on OrbiSkate (the system keyboard's)");
    if (!within(p, "chat", 1, 3000)) return result(L, "one line every 3 s");
    return result(L, chat_say(text.c_str()) ? "" : "not in a session, or chat is off");
}

// A line only this player sees, under the plugin's name, 5 a second. The colour is checked, not drawn.
int api_chat_notice(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "chat.local", "reskate.chat.notice");
    const auto text = text_arg(L, 1, 200, "a chat line");
    if (text.empty()) luaL_argerror(L, 1, "a chat line, not empty");
    for (const unsigned char c : text)
        if (c < 0x20) luaL_argerror(L, 1, "a chat line is one line of text");
    if (!within(p, "notice", 5, 1000)) return result(L, "more than 5 lines in a second");
    chat_console_line((p.id + ": " + text).c_str(), 0);
    return result(L, "");
}

// --- session (plugin_api_ui.cpp): OrbiSkate's online session; a player's id is its account id --------------------------
void push_member(lua_State *L, const OnlineMember &m) {
    lua_createtable(L, 0, 5);
    lua_pushstring(L, std::to_string(m.account_id).c_str());
    lua_setfield(L, -2, "id");
    lua_pushstring(L, m.name);
    lua_setfield(L, -2, "name");
    lua_pushboolean(L, m.slot == online_slot());
    lua_setfield(L, -2, "me");
    lua_pushboolean(L, m.host);
    lua_setfield(L, -2, "host");
    lua_pushboolean(L, 0); // no dedicated server on OrbiSkate
    lua_setfield(L, -2, "server");
}

int members(lua_State *L, const char *what, OnlineMember (&out)[ONLINE_MEMBERS_MAX]) {
    need(L, plugin_of(L), "session.read", what);
    return online_slot() < 0 ? 0 : online_members(out, ONLINE_MEMBERS_MAX);
}

int api_session_active(lua_State *L) {
    need(L, plugin_of(L), "session.read", "reskate.session.active");
    lua_pushboolean(L, online_slot() >= 0);
    return 1;
}

int api_session_dedicated(lua_State *L) {
    need(L, plugin_of(L), "session.read", "reskate.session.is_dedicated");
    lua_pushboolean(L, 0);
    return 1;
}

int api_session_players(lua_State *L) {
    OnlineMember m[ONLINE_MEMBERS_MAX];
    const int count = members(L, "reskate.session.players", m);
    lua_createtable(L, count, 0);
    for (int i = 0; i < count; ++i) {
        push_member(L, m[i]);
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

int find_member(lua_State *L, const char *what, bool host) {
    OnlineMember m[ONLINE_MEMBERS_MAX];
    const int count = members(L, what, m);
    for (int i = 0; i < count; ++i)
        if (host ? m[i].host != 0 : m[i].slot == online_slot()) {
            push_member(L, m[i]);
            return 1;
        }
    lua_pushnil(L);
    return 1;
}

int api_session_me(lua_State *L) { return find_member(L, "reskate.session.me", false); }
int api_session_host(lua_State *L) { return find_member(L, "reskate.session.host", true); }
} // namespace

// skater_api.c reads the map each tick ("" outside a level): the name plugin_host.cpp's set_level is given on PC.
std::string current_level() { return rs_skater_map(); }

void game_tick() {
    camera_tick();
    hud_tick();
    float m[16];
    const double now = now_ms();
    if (!rs_skater_transform(m) || (m[12] == 0 && m[13] == 0 && m[14] == 0)) {
        g_skater = {};
        return;
    }
    auto &s = g_skater;
    if (s.have && now > s.ms) {
        const double dt = (now - s.ms) / 1000;
        const float dx = m[12] - s.at[0], dy = m[13] - s.at[1], dz = m[14] - s.at[2];
        const double flat = std::sqrt(dx * dx + dz * dz) / dt;
        const bool jumped = std::sqrt(dx * dx + dy * dy + dz * dz) / dt > kTeleportedSpeed;
        s.speed = jumped ? 0 : static_cast<float>(flat);
        s.vertical = jumped ? 0 : static_cast<float>(dy / dt);
    }
    s.at[0] = m[12], s.at[1] = m[13], s.at[2] = m[14];
    if (const float flat = std::sqrt(m[8] * m[8] + m[10] * m[10]); flat > 0.01f) s.heading = std::atan2(m[8], m[10]); // forward = (sin h, 0, cos h)
    const uint32_t state = rs_skater_physics_state();
    const bool airborne = state == 200 || state == 201;
    if (airborne && !s.airborne) s.air_from = now;
    s.airborne = airborne;
    s.ms = now;
    s.have = true;
}

void install_game(Plugin &, lua_State *L) {
    add_functions(L, "skater", {{"get", api_skater_get}, {"position", api_skater_position}, {"heading", api_skater_heading},
                                {"speed", api_skater_speed}, {"on_ground", api_skater_on_ground}, {"teleport", api_skater_teleport},
                                {"noclip", api_skater_noclip}, {"boost", api_skater_boost}});
    add_functions(L, "hud", {{"hide", api_hud_hide}});
    install_hud(L);
    add_functions(L, "time", {{"slow", api_time_slow}, {"speed", api_time_speed}});
    add_functions(L, "world", {{"time", api_world_time}, {"set_time", api_world_set_time}});
    add_functions(L, "ui", {{"toast", api_ui_toast}});
    add_functions(L, "console", {{"print", api_console_print}, {"command", api_console_command}});
    add_functions(L, "chat", {{"send", api_chat_send}, {"notice", api_chat_notice}});
    install_camera(L);
    add_functions(L, "session", {{"active", api_session_active}, {"is_dedicated", api_session_dedicated}, {"players", api_session_players},
                                 {"me", api_session_me}, {"host", api_session_host}});
}
} // namespace plug

// console.c console_tick, game thread: the longest plugin command the line starts with, run; 0 when none is.
extern "C" int plugins_console(int argc, char **argv) {
    using namespace plug;
    for (int count = std::min(argc, 3); count > 0; --count) {
        std::string name;
        for (int i = 0; i < count; ++i) name += (i ? " " : "") + lower(argv[i]);
        const auto found = g_commands.find(name);
        if (found == g_commands.end()) continue;
        Plugin &p = *found->second;
        const auto ref = p.commands.find(name);
        if (!p.running || !p.L || ref == p.commands.end()) return 0;
        try {
            lua_getref(p.L, ref->second);
            lua_createtable(p.L, argc - count, 0);
            for (int i = count; i < argc; ++i) {
                lua_pushstring(p.L, argv[i]);
                lua_rawseti(p.L, -2, i - count + 1);
            }
            call(p, 1, "the command " + name);
        } catch (const std::exception &e) {
            rs_log("OrbiSkate: plugins: the command %s: %.200s", name.c_str(), e.what());
        }
        return 1;
    }
    return 0;
}
