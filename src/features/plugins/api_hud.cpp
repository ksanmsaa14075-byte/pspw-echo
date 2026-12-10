// SPDX-License-Identifier: GPL-3.0-or-later
// reskate.hud.corner and reskate.hud.score_line: ReSkate plugin_api_world.cpp (the bindings, kept as they are),
// plugin_game_runtime.cpp hud_corner / score_line / score_line_refusal, Extension/UI/hud_corner.cpp and score_line.h.
// The corner is features/skater/hud_corner.c. The score line is not put into skate.'s score HUD as on PC
// (score_line_hud.cpp, a widget blueprint OrbiSkate has not found): OrbiSkate's overlay draws it in its top-left pills
// (plugins_score_rows).
#include "features/plugins/host.h"
extern "C" {
#include "features/online/online.h"
#include "features/plugins/plugins.h"
#include "features/profile/hub.h"
#include "features/skater/hud_corner.h"
#include "features/skater/score_hud.h"
}
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>

namespace plug {
namespace {
// --- the corner: each plugin's wish, hidden while one wants it (hud_corner.cpp ask) ---------------------------------
std::map<const Plugin *, bool> g_corner;
bool g_corner_held; // something of ours is left in skate.'s UI

bool corner_hidden() {
    return std::any_of(g_corner.begin(), g_corner.end(), [](const auto &wish) { return wish.second; });
}

// --- the score line (score_line.h) ------------------------------------------------------------------------------------
constexpr std::size_t kMostTricks = 5, kMostTrickBytes = 63;
constexpr double kMostPoints = 999'999'999, kLeaseMs = 500, kGameHoldMs = 500;

struct Line {
    std::vector<std::string> tricks; // newest last
    double points = 0, line = 0;
    float multiplier = 1, timer = 1;
    bool closed = false;
};

// LineOwner: one plugin's line at a time, held while it sets it again within kLeaseMs.
const Plugin *g_owner;
Line g_line;
double g_asked_ms, g_game_ms = -1e9; // the last ask, the last tick skate.'s own line was up
bool live(double now) { return g_owner && now - g_asked_ms < kLeaseMs; }

// plugin_game_runtime.cpp score_line_refusal, with what OrbiSkate can tell: no throwdown, challenge, activity or
// replay editor reader yet (an online session covers the throwdowns and matches).
const char *refusal() {
    if (online_slot() >= 0) return "never in a multiplayer session";
    if (rs_hub_pause_menu_open()) return "not while a menu is open";
    return nullptr;
}

// score_line_hud.cpp tick's status: why the line is not shown now ("" when it is).
std::string status(double now) {
    if (corner_hidden()) return "skate.'s HUD corner is hidden";
    if (const char *why = refusal()) return why;
    RsScoreHud hud;
    rs_score_hud(&hud);
    if (!hud.ready) return "skate.'s score HUD is not loaded";
    // GameLine: ActionActive, Multiplier (0 at rest, PC measure) or LineScore on, then game_hold_ms after all are idle.
    if (hud.action || hud.multiplier > 0 || hud.line_score > 0) g_game_ms = now;
    if (now - g_game_ms < kGameHoldMs) return "skate.'s own line is showing";
    return {};
}

// The overlay's rows ("value\tlabel" pills), written on the game thread, read on the overlay's.
char g_rows[2][48];
volatile int g_rows_lock;

void show(const Line *line) {
    char rows[2][48]{};
    if (line) {
        int n = 0;
        if (!line->closed && !line->tricks.empty()) { // the widget draws the newest 3
            std::string text;
            for (auto i = line->tricks.size() > 3 ? line->tricks.size() - 3 : 0; i < line->tricks.size(); i++)
                text += (text.empty() ? "" : " + ") + line->tricks[i];
            std::size_t cut = std::min<std::size_t>(text.size(), sizeof(rows[0]) - sizeof("\tTRICKS"));
            while (cut < text.size() && (static_cast<unsigned char>(text[cut]) & 0xc0) == 0x80) cut--; // whole UTF-8 characters
            std::snprintf(rows[n++], sizeof(rows[0]), "%.*s\tTRICKS", static_cast<int>(cut), text.c_str());
        }
        if (line->closed) std::snprintf(rows[n], sizeof(rows[0]), "%.0f\tLINE", line->line);
        else if (line->line > 0) std::snprintf(rows[n], sizeof(rows[0]), "%.0f  x%g  LINE %.0f\tSCORE", line->points, line->multiplier, line->line);
        else std::snprintf(rows[n], sizeof(rows[0]), "%.0f  x%g\tSCORE", line->points, line->multiplier);
    }
    while (__sync_lock_test_and_set(&g_rows_lock, 1)) {}
    std::memcpy(g_rows, rows, sizeof(rows));
    __sync_lock_release(&g_rows_lock);
}

// --- bindings (plugin_api_world.cpp) ----------------------------------------------------------------------------------
int api_hud_corner(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "hud", "reskate.hud.corner");
    if (lua_toboolean(L, 1)) g_corner[&p] = true;
    else g_corner.erase(&p);
    return result(L, "");
}

// plugin_api.cpp text_problem, for a trick's name (at most 63 bytes: the 511 units limit cannot be reached).
const char *text_problem(const char *text, std::size_t size) {
    for (std::size_t at = 0; at < size;) {
        const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(text[i]); };
        const unsigned lead = byte(at);
        std::size_t length = 1;
        char32_t c = lead;
        if (lead >= 0xc2 && lead <= 0xdf) length = 2, c = lead & 0x1f;
        else if (lead >= 0xe0 && lead <= 0xef) length = 3, c = lead & 0x0f;
        else if (lead >= 0xf0 && lead <= 0xf4) length = 4, c = lead & 0x07;
        else if (lead >= 0x80) return "a text must be UTF-8";
        if (!lead) return "a text cannot hold a NUL character";
        if (at + length > size) return "a text must be UTF-8";
        for (std::size_t i = 1; i < length; ++i) {
            if ((byte(at + i) & 0xc0) != 0x80) return "a text must be UTF-8";
            c = c << 6 | (byte(at + i) & 0x3f);
        }
        if ((length == 3 && (c < 0x800 || (c >= 0xd800 && c <= 0xdfff))) || (length == 4 && (c < 0x10000 || c > 0x10ffff)))
            return "a text must be UTF-8";
        at += length;
    }
    return nullptr;
}

// plugin_game_runtime.cpp score_line, then score_line::ask (LineOwner).
std::string ask(Plugin &p, std::optional<Line> line) {
    const double now = now_ms();
    if (line)
        if (const char *why = refusal()) {
            if (g_owner == &p) g_owner = nullptr; // a refused line does not stay up
            return why;
        }
    if (!line) {
        if (g_owner == &p) g_owner = nullptr;
        return {};
    }
    if (g_owner && g_owner != &p && live(now)) return g_owner->id + " shows its line there";
    g_owner = &p;
    g_line = std::move(*line);
    g_asked_ms = now;
    return status(now);
}

int api_hud_score_line(lua_State *L) {
    auto &plugin = plugin_of(L);
    need(L, plugin, "hud.score", "reskate.hud.score_line");
    if (lua_isnoneornil(L, 1)) return result(L, ask(plugin, std::nullopt));
    if (!lua_istable(L, 1)) luaL_error(L, "reskate.hud.score_line takes a table, or nil to clear the line");
    static constexpr std::array<std::string_view, 6> keys{"tricks", "points", "line", "multiplier", "timer", "closed"};
    lua_pushnil(L);
    while (lua_next(L, 1)) {
        if (lua_type(L, -2) != LUA_TSTRING) luaL_error(L, "reskate.hud.score_line: a line's keys are tricks, points, line, multiplier, timer and closed");
        std::size_t length = 0;
        const char *name = lua_tolstring(L, -2, &length);
        if (std::find(keys.begin(), keys.end(), std::string_view(name, length)) == keys.end()) {
            const std::string shown(name, std::min<std::size_t>(length, 32));
            luaL_error(L, "reskate.hud.score_line: no key \"%s\" (tricks, points, line, multiplier, timer, closed)", shown.c_str());
        }
        lua_pop(L, 1);
    }
    Line line;
    lua_getfield(L, 1, "tricks");
    const int list = lua_gettop(L);
    if (!lua_isnil(L, list)) {
        constexpr const char *not_list = "reskate.hud.score_line: tricks is a list of names, newest last";
        if (!lua_istable(L, list)) luaL_error(L, "%s", not_list);
        const auto count = static_cast<int>(lua_objlen(L, list));
        int entries = 0;
        lua_pushnil(L);
        while (lua_next(L, list)) {
            ++entries;
            lua_pop(L, 1);
        }
        if (entries != count) luaL_error(L, "%s", not_list);
        if (count > static_cast<int>(kMostTricks)) luaL_error(L, "reskate.hud.score_line: at most 5 tricks");
        for (int index = 1; index <= count; ++index) {
            lua_rawgeti(L, list, index);
            if (lua_type(L, -1) != LUA_TSTRING) luaL_error(L, "%s", not_list);
            std::size_t length = 0;
            const char *text = lua_tolstring(L, -1, &length);
            const std::string_view trick(text, length);
            if (trick.empty() || trick.size() > kMostTrickBytes) luaL_error(L, "reskate.hud.score_line: a trick's name is 1 to 63 bytes");
            if (const auto why = text_problem(text, length)) luaL_error(L, "reskate.hud.score_line: %s", why);
            if (std::any_of(trick.begin(), trick.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; }))
                luaL_error(L, "reskate.hud.score_line: a trick's name holds no control characters");
            line.tricks.emplace_back(trick);
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
    // A number field: a Lua number (not a string), finite and within its range.
    const auto number = [&](const char *name, double fallback, double low, double high, const char *range) {
        lua_getfield(L, 1, name);
        double value = fallback;
        if (!lua_isnil(L, -1)) {
            if (lua_type(L, -1) != LUA_TNUMBER) luaL_error(L, "reskate.hud.score_line: %s is a number", name);
            value = lua_tonumber(L, -1);
            if (!(value >= low && value <= high)) luaL_error(L, "reskate.hud.score_line: %s is %s", name, range);
        }
        lua_pop(L, 1);
        return value;
    };
    line.points = std::floor(number("points", 0, 0, kMostPoints, "0 to 999999999"));
    line.line = std::floor(number("line", 0, 0, kMostPoints, "0 to 999999999"));
    line.multiplier = static_cast<float>(number("multiplier", 1, 1, 99, "1 to 99"));
    line.timer = static_cast<float>(number("timer", 1, 0, 1, "0 to 1"));
    lua_getfield(L, 1, "closed");
    if (!lua_isnil(L, -1) && !lua_isboolean(L, -1)) luaL_error(L, "reskate.hud.score_line: closed is true or false");
    line.closed = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return result(L, ask(plugin, std::move(line)));
}
} // namespace

void install_hud(lua_State *L) { add_functions(L, "hud", {{"corner", api_hud_corner}, {"score_line", api_hud_score_line}}); }

void hud_tick() {
    // A stopped plugin's wishes go with it (plugin_game_runtime.cpp, on stop).
    std::erase_if(g_corner, [](const auto &wish) { return !wish.first->running; });
    if (g_owner && !g_owner->running) g_owner = nullptr;
    const bool hidden = corner_hidden();
    if (hidden || g_corner_held) g_corner_held = !rs_hud_corner_tick(hidden);
    const double now = now_ms();
    if (g_owner && !live(now)) g_owner = nullptr; // not set again within the lease: let go
    if (g_owner && refusal()) g_owner = nullptr; // refused at the call and every tick
    const bool shown = status(now).empty();       // every tick: skate.'s own line is watched before a plugin asks
    show(g_owner && shown ? &g_line : nullptr);
}
} // namespace plug

int plugins_score_rows(char rows[][48], int most) {
    using namespace plug;
    int n = 0;
    while (__sync_lock_test_and_set(&g_rows_lock, 1)) {}
    for (; n < most && n < 2 && g_rows[n][0]; n++) std::memcpy(rows[n], g_rows[n], sizeof(g_rows[n]));
    __sync_lock_release(&g_rows_lock);
    return n;
}
