// SPDX-License-Identifier: GPL-3.0-or-later
// Internal to the plugin host (plugins.cpp) and its API modules (api_*.cpp): one plugin's VM and the helpers every
// binding shares, as ReSkate's plugin_vm.h and plugin_api.h. Everything here runs on the game thread (client tick).
#pragma once
#include "lua.h"
#include "lualib.h"
#include "rapidjson/document.h"
#include <initializer_list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

// A plugin's own files on the console: <id>/storage.json and <id>/data/ (ReSkate's mods/plugin_data/<id>).
#ifndef RS_PLUGIN_DATA
#define RS_PLUGIN_DATA "/data/OrbiSkate/plugins"
#endif

namespace plug {
struct Timer {
    double due, every;
    int function;
};

struct Chunk {
    std::string name, bytecode; // name as the package spells it
};

struct Plugin {
    std::string id, directory, entry, code_root;
    std::set<std::string> permissions;           // reskate-plugin.json "permissions", checked by need()
    std::vector<std::string> domains;            // "domains": the hosts net.http may reach
    std::string fingerprint;                     // of the manifest and sources, what the player's approval holds for
    std::map<std::string, Chunk> chunks;         // lowercase path in the package
    lua_State *L = nullptr;
    bool running = false, halted = false, over_memory = false, timed = false;
    std::size_t memory = 0;
    double deadline = 0;
    unsigned interrupts = 0;
    int script_thread = 0, modules = 0, next_timer = 1;
    std::map<std::string, std::vector<int>> handlers;
    std::map<int, Timer> timers;
    std::set<std::string> loading_modules, told; // told: the events and functions it was warned about once
    std::vector<double> errors;
    rapidjson::Document storage;                 // reskate.storage, an object read on first use (api_data.cpp)
    bool storage_loaded = false, storage_dirty = false;
    double files_second = 0;                     // the second reskate.files counts its calls in
    int file_calls = 0;
    std::map<std::string, std::vector<double>> recent; // api_game.cpp: when each limited call was made, by kind
    std::map<std::string, int> commands;          // api_game.cpp: reskate.console.command's names, their function
    int page = 0, ui = 0;                         // api_menu.cpp: reskate.menu.page's function, the `ui` table it gets
    std::string page_title;
};

double now_ms();
std::string lower(std::string s);
std::string safe_relative_path(const std::string &path);
std::string read_text(const std::string &path, std::size_t most);

void say(const Plugin &p, const char *level, const std::string &text);
Plugin &plugin_of(lua_State *L);
// plugin_api.cpp need / permitted: a Lua error naming the permission reskate-plugin.json lacks.
void need(lua_State *L, Plugin &p, const char *permission, const char *what);
Plugin &permitted(lua_State *L, const char *permission, const char *what);
// Says once for this plugin that `what` is not in OrbiSkate, and why; returns the nil, reason pair Lua gets.
int unavailable(lua_State *L, const char *what, const char *why = "not in OrbiSkate (PS4)");
int failed(lua_State *L, const std::string &why); // nil, why
int result(lua_State *L, const std::string &why); // true, or false, why
std::string text_of(lua_State *L, int index);
void push_vector(lua_State *L, const float v[3]);
void position_of(lua_State *L, int index, const char *what, float out[3]); // a finite vector within 100 km

// The function and its `count` arguments on top: false after an error (reported) or when it is not running.
bool call(Plugin &p, int count, const std::string &what);
// Each handler of `event` with what `push` leaves on the stack (it returns how many values).
template <class Push> void fire_with(Plugin &p, const char *event, Push push) {
    const auto found = p.handlers.find(event);
    if (found == p.handlers.end()) return;
    const auto handlers = found->second; // a handler may add others
    for (const int handler : handlers) {
        if (!p.running) return;
        lua_getref(p.L, handler);
        call(p, push(p.L), std::string("the ") + event + " handler");
    }
}
void fire(Plugin &p, const char *event, std::initializer_list<std::string> texts = {});

using Functions = std::initializer_list<std::pair<const char *, lua_CFunction>>;
// plugin_api.cpp add_functions: into reskate[field] (made when missing; "a.b" for one nested), reskate on top.
void add_functions(lua_State *L, const char *field, Functions functions);
int open_table(lua_State *L, const std::string &table); // reskate[table] pushed (made when missing): how many tables

// The API modules, installed in this order over the reskate table on top: every ReSkate name first (unavailable),
// then what OrbiSkate has, which replaces it.
void install_stubs(lua_State *L);
void install_data(lua_State *L);            // api_data.cpp: json, hash, storage, package, files
void install_menu(Plugin &p, lua_State *L); // api_menu.cpp: menu.page and its `ui` table
void menu_tick(const std::vector<std::unique_ptr<Plugin>> &plugins); // api_menu.cpp: the page the menu shows, run
void install_game(Plugin &p, lua_State *L); // api_game.cpp: what needs the game (the host test has its own)
void install_camera(lua_State *L);          // api_camera.cpp: reskate.camera, from install_game
void camera_tick();                         // api_camera.cpp: from game_tick
bool within(Plugin &p, const char *kind, std::size_t count, double window); // api_game.cpp: at most `count` calls in `window` ms
void install_hud(lua_State *L);             // api_hud.cpp: hud.corner, hud.score_line (from install_game)
void install_audio(lua_State *L);           // api_audio.cpp: audio, voice.set_volume (console only, as api_game)
void audio_tick();                          // api_audio.cpp: each tick after game_tick, on the game thread

// api_data.cpp: Lua values to JSON and back (plugin_api.cpp to_json / push_json_value), and the storage written out.
// `a` owns what the value points to (a Document's allocator).
rapidjson::Value lua_to_json(lua_State *L, int index, rapidjson::Document::AllocatorType &a);
void push_json(lua_State *L, const rapidjson::Value &value);
void save_storage(Plugin &p);

// api_game.cpp: the level being played ("" in menus), as level.current and level_loaded give it; game_tick, before
// the plugins' own tick, samples the skater (its speed comes from two ticks).
std::string current_level();
void game_tick();
void hud_tick(); // api_hud.cpp, from game_tick: the corner and the score line
} // namespace plug
