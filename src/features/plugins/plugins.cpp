// SPDX-License-Identifier: GPL-3.0-or-later
// Luau plugins: port of ReSkate's Extension/Plugins. An enabled mod with a reskate-plugin.json
// ({"api":1,"entry":"plugin/main.lua","side":"client"}) runs its entry in a sandboxed Luau VM of its own (vendored
// Luau, MIT, reference/ReSkate/External/luau), as plugin_vm.cpp does: luaL_openlibs, luaL_sandbox, a sandboxed script
// thread, the time limits (100 ms said, 1000 ms stopped) checked at Luau's interrupts, a memory limit.
//
// This file is the host and the base set of plugin_api.cpp (api_version / id / side, Enums, log, on, time, print,
// require, level). Every other name of ReSkate's API exists too (api_stubs.cpp): what OrbiSkate has is bound by the
// API modules (api_*.cpp, host.h), the rest says once that it is not in OrbiSkate and returns nil and why. A function
// checks the permission reskate-plugin.json grants, as ReSkate's do; an unknown permission refuses the manifest.
//
// Every source file of the package is read and compiled once, on a thread with a stack of its own (the parser
// recurses), before the first tick; the VMs only run on the game thread (client tick). No exception leaves
// plugins_tick.
#include "features/plugins/plugins.h"
#include "features/plugins/host.h"
#include "features/mods/enabled.h"
#include "modmerge/vfs/io.h"
#include "../../../Launcher/src/json.h"
#include "luacode.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>

extern "C" {
void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int cfg_enabled(const char *key);
uint64_t sceKernelGetProcessTime(void);
bool mm_heap_init(void);
int scePthreadAttrInit(void **attr);
int scePthreadAttrSetstacksize(void **attr, unsigned long size);
int scePthreadAttrDestroy(void **attr);
int scePthreadCreate(void **thread, void **attr, void *(*fn)(void *), void *arg, const char *name);
int scePthreadJoin(void *thread, void **ret);
}

namespace fs = std::filesystem;

namespace plug {
namespace {
constexpr int kApi = 1;
constexpr std::size_t kManifestBytes = 64u << 10, kSourceBytes = 1u << 20, kMostSources = 512;
// ponytail: 32 MiB a VM (ReSkate 512 MB) out of the plugin's 96 MiB heap the merge also uses; raise it with the heap.
constexpr std::size_t kMemory = 32u << 20, kHandlers = 256, kTimers = 1024;
constexpr double kCallMs = 100, kHangMs = 1000;
constexpr int kErrors = 5; // more errors than this in 10 s stop the plugin (ReSkate Limits)
constexpr double kErrorWindowMs = 10'000;

// plugin_api.cpp events and the permission each needs; `fired`: OrbiSkate calls its handlers. "unload" is never
// fired: the game's process ends without a call on the game thread (plugin_unload is not on it).
struct Event {
    const char *name, *permission;
    bool fired;
};
constexpr Event kEvents[] = {
    {"load", "", true}, {"unload", "", false}, {"tick", "", true}, {"level_loaded", "", true},
    {"level_unloading", "", true}, {"trick_started", "events.tricks", false}, {"trick_landed", "events.tricks", false},
    {"line_broken", "events.tricks", false}, {"draw", "overlay", false}, {"player_joined", "session.read", false},
    {"player_left", "session.read", false}, {"message", "net.session", false}, {"skater_state", "events.skater", false},
    {"bail", "events.skater", false}, {"chat", "chat.read", false}, {"track_changed", "music", false},
    {"throwdown", "throwdowns", false}, {"action", "input", false}, {"screen_closed", "ui.screen", false},
    {"board_landed", "events.skater", false}, {"body_hit", "events.skater", false}, {"bail_end", "events.skater", false},
    {"physics_step", "events.physics", false}, {"launch", "events.skater", false}, {"trick_notes", "events.tricks", false},
    {"throwdown_ui", "throwdowns", false}, {"touch", "session.skaters", false}, {"touch_end", "session.skaters", false},
    {"camera_cycle", "camera", true}, {"poll_answer", "server", false}, {"poll_closed", "server", false},
    {"favorites_changed", "menu", false}, {"menu_changed", "menu", false}};

// plugin_manifest.cpp permissions: a manifest with any other name is refused.
constexpr const char *kPermissions[] = {
    "console", "storage", "overlay", "menu", "ui.screen", "input", "input.write", "hud", "events.tricks", "events.skater",
    "skater.read", "skater.teleport", "skater.control", "skater.animation", "trainer", "camera", "world.raycast",
    "world.vehicles", "world.physics", "world.physics.observe", "world.physics.reuse", "world.objects", "world.entities",
    "world.environment", "world.ai", "travel", "session.read", "session.skaters", "session.nametags", "net.session",
    "net.http", "voice.control", "chat.read", "chat.send", "chat.local", "chat.commands", "server", "server.parks",
    "throwdowns", "replay", "music", "progression.read", "settings.read", "audio.ui", "audio", "outfit", "board",
    "mods.read", "events.physics", "game.speed", "files", "variants", "settings.write", "room", "capture", "effects",
    "events.physics.geometry", "viewmodel", "strings", "outfit.stand_ins", "objects.physics", "marker.read", "ui.models",
    "hud.score", "effects.game", "screen.shader", "world.shader", "world.sets", "skater.copy", "files.folders"};

// plugin_api.h's word lists (Enums.*); Enums.Key is key_names' names. An aggregate, not std::pair: only aggregate
// initialization extends the life of each list's word array to the table's; through pair's constructor the arrays
// died after the table was built and plugins_tick read freed words (SIGSEGV on the console).
using Words = std::initializer_list<const char *>;
struct Enum {
    const char *name;
    Words words;
};
const Enum kEnums[] = {
    {"LogLevel", {"info", "warn", "error"}},
    {"Align", {"left", "centre", "center", "right"}},
    {"Launch", {"grind", "ollie", "no_comply", "boneless"}},
    {"Stance", {"regular", "goofy"}},
    {"Pop", {"low", "mid", "high"}},
    {"Space", {"local", "world"}},
    {"Throwdown", {"jam", "spot_battle", "skate"}},
    {"Card", {"skate", "spot", "spot_battle", "jam"}},
    {"EntityStatus", {"waiting", "loading", "missing", "ready", "hidden"}},
    {"Target", {"all", "server"}},
    {"ItemSource", {"mod", "changed", "game", "unknown"}},
    {"MenuPage", {"multiplayer", "mod_options", "mod_manager"}},
    {"Key", {"Enter", "Backspace", "Escape", "End", "Home", "PageUp", "PageDown", "Space", "Shift", "Ctrl", "Alt", "Tab",
             "Left", "Up", "Right", "Down", "[", "]", "Delete", "LeftMouse", "RightMouse", "MiddleMouse"}}};

bool ends_with_lua(const std::string &path) {
    const auto l = lower(path);
    return l.ends_with(".lua") || l.ends_with(".luau");
}

std::vector<std::unique_ptr<Plugin>> g_plugins;
double g_last_tick;
std::string g_level; // the level the plugins were last told of
} // namespace

double now_ms() { return static_cast<double>(sceKernelGetProcessTime()) / 1000.0; }

std::string lower(std::string s) {
    for (auto &c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return s;
}

// plugin_manifest.cpp safe_relative_path: a path inside the package, or empty.
std::string safe_relative_path(const std::string &path) {
    if (path.empty() || path.size() > 260 || path.front() == '/') return {};
    for (const unsigned char c : path)
        if (c < 0x20 || c > 0x7e || c == '\\' || c == ':') return {};
    for (std::size_t start = 0; start <= path.size();) {
        const auto end = std::min(path.find('/', start), path.size());
        const auto segment = path.substr(start, end - start);
        if (segment.empty() || segment == "." || segment == ".." || segment.back() == '.' || segment.back() == ' ') return {};
        start = end + 1;
    }
    return path;
}

std::string read_text(const std::string &path, std::size_t most) {
    const auto bytes = mm::read_file(path);
    if (bytes.size() > most) throw std::runtime_error("is larger than " + std::to_string(most >> 10) + " KB");
    return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
}

// A plugin's line that repeats its previous one is logged at the 2nd, 4th, 8th... time only, with its count: a line
// logged each tick (Skate3Improved's "throwdown documents refused") filled 77% of the console log and slowed the game.
void say(const Plugin &p, const char *level, const std::string &text) {
    static std::mutex lock;
    static std::map<const Plugin *, std::pair<std::string, unsigned>> last;
    std::string line = std::string(level) + text.substr(0, 600);
    std::lock_guard guard{lock};
    auto &[previous, repeats] = last[&p];
    if (line == previous) {
        if ((++repeats & (repeats + 1)) == 0) // repeats + 1 times, a power of two
            rs_log("OrbiSkate: plugin %s: %s (%u times)", p.id.c_str(), line.c_str(), repeats + 1);
        return;
    }
    if (repeats & (repeats + 1)) rs_log("OrbiSkate: plugin %s: previous line %u times in all", p.id.c_str(), repeats + 1);
    previous = std::move(line), repeats = 0;
    rs_log("OrbiSkate: plugin %s: %s", p.id.c_str(), previous.c_str());
}

namespace {
// --- reading the packages (worker thread) ---------------------------------------------------------------------------

bool lower_host(std::string &name) {
    name = lower(name);
    return !name.empty() && name.size() <= 253 && name.front() != '.' && name.back() != '.' &&
           name.find("..") == std::string::npos && name.find('.') != std::string::npos &&
           std::all_of(name.begin(), name.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-'; });
}

// plugin_manifest.cpp parse_manifest: the same rules for api, entry, side, permissions and domains. "folders",
// "content" and "effects" only need their permission: what they open is not in OrbiSkate.
void read_manifest(Plugin &p, const std::string &text) {
    Json json;
    if (!JsonParser::parse(text, json) || json.type != Json::Obj) throw std::runtime_error("reskate-plugin.json is not a JSON object");
    const Json *api = json.get("api"), *entry = json.get("entry"), *side = json.get("side");
    if (!api || api->type != Json::Num || api->num != static_cast<double>(static_cast<long long>(api->num)) || api->num < 1)
        throw std::runtime_error("reskate-plugin.json needs \"api\": the API version it was written for (1)");
    if (api->num > kApi) throw std::runtime_error("written for plugin API " + std::to_string(static_cast<long long>(api->num)) + ", OrbiSkate has API 1");
    if (!entry || entry->type != Json::Str || (p.entry = safe_relative_path(entry->str)).empty() || !ends_with_lua(p.entry))
        throw std::runtime_error("\"entry\" must be a .lua or .luau file inside the mod folder");
    if (side) {
        const auto name = side->type == Json::Str ? side->str : std::string{};
        if (name == "server") throw std::runtime_error("a server plugin: OrbiSkate is no session authority");
        if (name != "client" && name != "both") throw std::runtime_error("\"side\" must be \"client\", \"server\" or \"both\"");
    }
    if (const Json *list = json.get("permissions")) {
        if (list->type != Json::Arr) throw std::runtime_error("\"permissions\" must be a list of names");
        for (const auto &item : list->arr) {
            if (item.type != Json::Str) throw std::runtime_error("\"permissions\" must be a list of names");
            if (std::none_of(std::begin(kPermissions), std::end(kPermissions), [&](const char *k) { return item.str == k; }))
                throw std::runtime_error("unknown permission \"" + item.str + "\": check the spelling, or update OrbiSkate");
            p.permissions.insert(item.str);
        }
    }
    for (const auto &[needs, also] : {std::pair{"events.physics.geometry", "events.physics"}, {"world.physics.reuse", "world.physics"},
                                      {"effects.game", "effects"}})
        if (p.permissions.contains(needs) && !p.permissions.contains(also))
            throw std::runtime_error(std::string(needs) + " also needs the " + also + " permission");
    if (const Json *list = json.get("domains")) {
        if (list->type != Json::Arr || list->arr.size() > 16) throw std::runtime_error("\"domains\" must be a list of at most 16 host names");
        for (const auto &item : list->arr) {
            std::string name = item.type == Json::Str ? item.str : std::string{};
            if (!lower_host(name))
                throw std::runtime_error("\"" + item.str + "\" is not a host name for \"domains\" (such as api.example.com: no scheme, port, path or *)");
            p.domains.push_back(name);
        }
        if (!p.domains.empty() && !p.permissions.contains("net.http"))
            throw std::runtime_error("\"domains\" is for web requests: add the \"net.http\" permission too");
    }
    for (const auto &[field, permission] : {std::pair{"folders", "files.folders"}, {"content", "mods.read"}, {"effects", "effects"}})
        if (const Json *list = json.get(field); list && !(list->type == Json::Arr && list->arr.empty()) && !p.permissions.contains(permission))
            throw std::runtime_error(std::string("\"") + field + "\" needs the \"" + permission + "\" permission too");
    const auto slash = p.entry.rfind('/');
    p.code_root = slash == std::string::npos ? std::string{} : p.entry.substr(0, slash);
}

// plugin_approval.cpp plugin_snapshot's sources: every .lua/.luau under the entry's top folder, compiled.
void compile_sources(Plugin &p) {
    const auto first = p.entry.find('/');
    const std::string root = first == std::string::npos ? p.directory : p.directory + "/" + p.entry.substr(0, first);
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code status;
        if (!it->is_regular_file(status) || !ends_with_lua(it->path().string())) continue;
        if (p.chunks.size() == kMostSources) throw std::runtime_error("more than 512 source files");
        const auto name = it->path().lexically_relative(p.directory).generic_string();
        const auto source = read_text(it->path().string(), kSourceBytes);
        lua_CompileOptions options{};
        options.optimizationLevel = 1;
        options.debugLevel = 1;
        std::size_t size = 0;
        // Only text is ever loaded: the bytecode the VM gets is the compiler's own (a syntax error is in it).
        char *bytecode = luau_compile(source.data(), source.size(), &options, &size);
        if (!bytecode) throw std::runtime_error(name + " could not be compiled");
        p.chunks[lower(name)] = {name, std::string(bytecode, size)};
        std::free(bytecode);
    }
    if (ec) throw std::runtime_error(root + " could not be listed");
}

void *read_packages(void *) {
    std::vector<std::string> mods;
    try {
        mods = enabled_mods();
    } catch (const std::exception &e) {
        rs_log("OrbiSkate: plugins: mods.json: %.160s, no plugin", e.what());
        return nullptr;
    }
    for (const auto &mod : mods) {
        const std::string directory = RS_MODS_DIR "/" + mod;
        if (!mm::file_exists(directory + "/reskate-plugin.json")) continue;
        auto p = std::make_unique<Plugin>();
        p->id = mod;
        p->directory = directory;
        try {
            const auto text = read_text(directory + "/reskate-plugin.json", kManifestBytes);
            // ReSkate provides_plugin: a file with no "entry" (only "variants" or "resident") serves the merge, no code.
            if (Json j; JsonParser::parse(text, j) && j.type == Json::Obj && !j.get("entry")) continue;
            read_manifest(*p, text);
            compile_sources(*p);
            if (!p->chunks.contains(lower(p->entry))) throw std::runtime_error(p->entry + " is not in the package");
            g_plugins.push_back(std::move(p));
        } catch (const std::exception &e) {
            say(*p, "not loaded: ", e.what());
        }
    }
    return nullptr;
}

// --- the VM (game thread) -------------------------------------------------------------------------------------------

// plugin_vm.cpp allocate, on the plugin's own heap (operator new, src/modmerge/heap.cpp).
void *allocate(void *ud, void *ptr, std::size_t old_size, std::size_t new_size) {
    auto &p = *static_cast<Plugin *>(ud);
    if (!ptr) old_size = 0;
    if (new_size == 0) {
        ::operator delete(ptr);
        p.memory -= old_size;
        return nullptr;
    }
    if (new_size > old_size && p.memory - old_size + new_size > kMemory) {
        p.over_memory = true;
        return nullptr;
    }
    void *block = ::operator new(new_size, std::nothrow);
    if (!block) return nullptr;
    if (ptr) {
        std::memcpy(block, ptr, std::min(old_size, new_size));
        ::operator delete(ptr);
    }
    p.memory = p.memory - old_size + new_size;
    return block;
}

// plugin_vm.cpp interrupt: at Luau's safe points; once over a limit every safe point raises, so a pcall cannot hold it.
void interrupt(lua_State *L, int gc) {
    if (gc >= 0) return; // inside the collector, where raising is not allowed
    auto &p = *static_cast<Plugin *>(lua_callbacks(L)->userdata);
    if (!p.halted && (p.over_memory || (p.timed && (++p.interrupts & 63) == 0 && now_ms() > p.deadline))) p.halted = true;
    if (p.halted) luaL_error(L, "the plugin was stopped");
}

int traceback(lua_State *L) {
    std::string text = lua_isstring(L, 1) ? lua_tostring(L, 1) : "an error that is not a string";
    if (const char *trace = lua_debugtrace(L); trace && *trace) text += std::string("\n") + trace;
    lua_pushlstring(L, text.data(), text.size());
    return 1;
}

void stop(Plugin &p, const std::string &reason) {
    if (!p.running) return;
    p.running = false;
    p.halted = true;
    say(p, "stopped: ", reason);
}
} // namespace

Plugin &plugin_of(lua_State *L) {
    auto &p = *static_cast<Plugin *>(lua_callbacks(L)->userdata);
    if (p.halted) luaL_error(L, "the plugin was stopped");
    return p;
}

void need(lua_State *L, Plugin &p, const char *permission, const char *what) {
    if (!p.permissions.contains(permission)) luaL_error(L, "%s needs the \"%s\" permission in reskate-plugin.json", what, permission);
}

Plugin &permitted(lua_State *L, const char *permission, const char *what) {
    auto &p = plugin_of(L);
    need(L, p, permission, what);
    return p;
}

int failed(lua_State *L, const std::string &why) {
    lua_pushnil(L);
    lua_pushlstring(L, why.data(), why.size());
    return 2;
}

int result(lua_State *L, const std::string &why) {
    lua_pushboolean(L, why.empty());
    if (why.empty()) return 1;
    lua_pushlstring(L, why.data(), why.size());
    return 2;
}

int unavailable(lua_State *L, const char *what, const char *why) {
    auto &p = plugin_of(L);
    if (p.told.insert(what).second) say(p, "warn: ", std::string(what) + " is " + why + ": it returns nil");
    return failed(L, std::string(what) + " is " + why);
}

std::string text_of(lua_State *L, int index) {
    std::size_t length = 0;
    const char *text = luaL_tolstring(L, index, &length);
    std::string result(text, length);
    lua_pop(L, 1);
    return result;
}

void push_vector(lua_State *L, const float v[3]) { lua_pushvector(L, v[0], v[1], v[2]); }

void position_of(lua_State *L, int index, const char *what, float out[3]) {
    const float *v = luaL_checkvector(L, index);
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(v[i]) || std::fabs(v[i]) > 1e5f) luaL_error(L, "%s must be a finite position within 100 km", what);
        out[i] = v[i];
    }
}

// plugin_vm.cpp call: the function and its `count` arguments on top; a Lua error is reported, too many stop it.
bool call(Plugin &p, int count, const std::string &what) {
    lua_State *L = p.L;
    const int function = lua_gettop(L) - count;
    if (!p.running) {
        lua_settop(L, function - 1);
        return false;
    }
    lua_pushcfunction(L, traceback, "traceback");
    lua_insert(L, function);
    const double start = now_ms();
    p.deadline = start + kHangMs;
    p.timed = true;
    p.interrupts = 0;
    const int status = lua_pcall(L, count, 0, function);
    p.timed = false;
    const double took = now_ms() - start;
    if (status == LUA_OK && !p.halted) {
        lua_settop(L, function - 1);
        if (took > kCallMs) say(p, "warn: ", what + " took " + std::to_string(static_cast<int>(took)) + " ms, over its 100 ms");
        return true;
    }
    const std::string message = lua_isstring(L, -1) ? lua_tostring(L, -1) : "an error that is not a string";
    lua_settop(L, function - 1);
    if (p.over_memory || status == LUA_ERRMEM) stop(p, "it used more than 32 MB of memory");
    else if (p.halted) stop(p, what + " ran longer than 1000 ms");
    else {
        say(p, "error: ", what + ": " + message);
        const double now = now_ms();
        p.errors.push_back(now);
        std::erase_if(p.errors, [&](double at) { return now - at > kErrorWindowMs; });
        if (static_cast<int>(p.errors.size()) > kErrors) stop(p, "more than 5 errors in 10 s");
    }
    return false;
}

void fire(Plugin &p, const char *event, std::initializer_list<std::string> texts) {
    fire_with(p, event, [&](lua_State *L) {
        for (const auto &t : texts) lua_pushlstring(L, t.data(), t.size());
        return static_cast<int>(texts.size());
    });
}

void add_functions(lua_State *L, const char *field, Functions functions) {
    const int opened = open_table(L, field);
    for (const auto &[name, function] : functions) {
        lua_pushcfunction(L, function, name);
        lua_setfield(L, -2, name);
    }
    lua_pop(L, opened);
}

namespace {
// The module on top, from the package's compiled chunks, loaded in the sandboxed script thread.
bool load_chunk(Plugin &p, lua_State *L, const std::string &key) {
    const auto found = p.chunks.find(lower(key));
    if (found == p.chunks.end()) {
        lua_pushstring(L, "is not in the package");
        return false;
    }
    lua_getref(L, p.script_thread);
    lua_State *thread = lua_tothread(L, -1);
    lua_pop(L, 1);
    const std::string chunk = "@" + found->second.name;
    const int status = luau_load(thread, chunk.c_str(), found->second.bytecode.data(), found->second.bytecode.size(), 0);
    lua_xmove(thread, L, 1);
    return status == 0;
}

int api_log(lua_State *L) {
    auto &p = plugin_of(L);
    const auto message = text_of(L, 1);
    const std::string level = luaL_optstring(L, 2, "info");
    if (level != "info" && level != "warn" && level != "error") luaL_argerror(L, 2, "the level must be \"info\", \"warn\" or \"error\"");
    say(p, level == "info" ? "" : level == "warn" ? "warn: " : "error: ", message);
    return 0;
}

int api_print(lua_State *L) {
    auto &p = plugin_of(L);
    std::string line;
    for (int i = 1, count = lua_gettop(L); i <= count; ++i) line += (i > 1 ? "\t" : "") + text_of(L, i);
    say(p, "", line);
    return 0;
}

int api_on(lua_State *L) {
    auto &p = plugin_of(L);
    const std::string event = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    const auto known = std::find_if(std::begin(kEvents), std::end(kEvents), [&](const Event &e) { return event == e.name; });
    if (known == std::end(kEvents)) luaL_error(L, "there is no event \"%s\" in this ReSkate", event.c_str());
    if (*known->permission && !p.permissions.contains(known->permission))
        luaL_error(L, "the %s event needs the \"%s\" permission in reskate-plugin.json", event.c_str(), known->permission);
    if (!known->fired && p.told.insert("event " + event).second)
        say(p, "warn: ", "the " + event + " event is not in OrbiSkate yet: its handlers are never called");
    auto &list = p.handlers[event];
    if (list.size() >= kHandlers) luaL_error(L, "more than %d handlers for one event", static_cast<int>(kHandlers));
    lua_pushvalue(L, 2);
    list.push_back(lua_ref(L, -1));
    lua_pop(L, 1);
    return 0;
}

int api_now(lua_State *L) {
    plugin_of(L);
    lua_pushnumber(L, now_ms());
    return 1;
}

int timer(lua_State *L, bool repeat) {
    auto &p = plugin_of(L);
    const double ms = luaL_checknumber(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (!(ms >= (repeat ? 1 : 0)) || ms > 1e15) luaL_argerror(L, 1, repeat ? "must be 1 ms or more" : "must be 0 ms or more");
    if (p.timers.size() >= kTimers) luaL_error(L, "more than %d timers", static_cast<int>(kTimers));
    lua_pushvalue(L, 2);
    const int function = lua_ref(L, -1);
    lua_pop(L, 1);
    const int id = p.next_timer++;
    p.timers[id] = {now_ms() + ms, repeat ? ms : 0, function};
    lua_pushinteger(L, id);
    return 1;
}
int api_after(lua_State *L) { return timer(L, false); }
int api_every(lua_State *L) { return timer(L, true); }
int api_cancel(lua_State *L) {
    auto &p = plugin_of(L);
    if (const auto found = p.timers.find(luaL_checkinteger(L, 1)); found != p.timers.end()) {
        lua_unref(L, found->second.function);
        p.timers.erase(found);
    }
    return 0;
}

// plugin_api.cpp level: {name = ...} while a level is played, nil in menus.
int api_level(lua_State *L) {
    plugin_of(L);
    const auto name = current_level();
    if (name.empty()) {
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, 0, 1);
    lua_pushlstring(L, name.data(), name.size());
    lua_setfield(L, -2, "name");
    return 1;
}

// plugin_api.cpp require: a path in the package from the entry's folder, ".luau" then ".lua" when it has none; each
// module runs once and its value is kept.
int api_require(lua_State *L) {
    auto &p = plugin_of(L);
    std::string name = luaL_checkstring(L, 1);
    if (name.starts_with("./")) name.erase(0, 2);
    const auto relative = safe_relative_path(name);
    if (relative.empty()) luaL_error(L, "require(\"%s\"): a module is a path inside the plugin's package, with no ..", name.c_str());
    const auto in_root = [&](const std::string &path) { return p.code_root.empty() ? path : p.code_root + "/" + path; };
    std::vector<std::string> candidates;
    if (ends_with_lua(relative)) candidates.push_back(in_root(relative));
    else candidates = {in_root(relative + ".luau"), in_root(relative + ".lua")};
    std::string key;
    for (const auto &c : candidates)
        if (key.empty() && p.chunks.contains(lower(c))) key = lower(c);
    if (key.empty()) luaL_error(L, "require(\"%s\"): there is no %s", name.c_str(), candidates.front().c_str());
    lua_getref(L, p.modules);
    lua_getfield(L, -1, key.c_str());
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);
    if (p.loading_modules.contains(key)) luaL_error(L, "require(\"%s\"): it requires itself, through another module", name.c_str());
    p.loading_modules.insert(key);
    struct Done {
        Plugin &p;
        std::string key;
        ~Done() { p.loading_modules.erase(key); }
    } done{p, key};
    if (!load_chunk(p, L, key)) lua_error(L);
    lua_call(L, 0, 1);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_pushboolean(L, 1);
    }
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, key.c_str());
    return 1;
}

void push_words(lua_State *L, const char *name, const auto &words, auto word) {
    lua_newtable(L);
    for (const auto &w : words) {
        lua_pushstring(L, word(w));
        lua_setfield(L, -2, word(w));
    }
    lua_setreadonly(L, -1, true);
    lua_setfield(L, -2, name);
}

// The table on top and every table in it read-only (reskate.throwdowns.flag is one level down).
void lock(lua_State *L, int depth) {
    lua_pushnil(L);
    while (lua_next(L, -2)) {
        if (lua_istable(L, -1) && depth > 0) lock(L, depth - 1);
        lua_pop(L, 1);
    }
    lua_setreadonly(L, -1, true);
}

// plugin_api.cpp Api::install.
void install(Plugin &p, lua_State *L) {
    lua_createtable(L, 0, 64);
    lua_pushinteger(L, kApi);
    lua_setfield(L, -2, "api_version");
    lua_pushlstring(L, p.id.data(), p.id.size());
    lua_setfield(L, -2, "id");
    lua_pushstring(L, "client");
    lua_setfield(L, -2, "side");
    lua_createtable(L, 0, 16);
    push_words(L, "Side", Words{"client", "server", "both"}, [](const char *w) { return w; });
    push_words(L, "Event", kEvents, [](const Event &e) { return e.name; });
    for (const auto &[name, words] : kEnums) push_words(L, name, words, [](const char *w) { return w; });
    lua_setreadonly(L, -1, true);
    lua_setfield(L, -2, "Enums");
    install_stubs(L);
    lua_pushcfunction(L, api_log, "log");
    lua_setfield(L, -2, "log");
    lua_pushcfunction(L, api_on, "on");
    lua_setfield(L, -2, "on");
    add_functions(L, "time", {{"now", api_now}, {"after", api_after}, {"every", api_every}, {"cancel", api_cancel}});
    add_functions(L, "level", {{"current", api_level}});
    install_data(L);
    install_menu(p, L);
    install_game(p, L);
    install_audio(L);
    lock(L, 2);
    lua_setglobal(L, "reskate");
    lua_pushcfunction(L, api_print, "print");
    lua_setglobal(L, "print");
    lua_pushcfunction(L, api_require, "require");
    lua_setglobal(L, "require");
}

// plugin_vm.cpp Plugin::load.
void start(Plugin &p) {
    p.L = lua_newstate(allocate, &p);
    if (!p.L) {
        say(p, "not loaded: ", "its VM could not be created");
        return;
    }
    lua_gc(p.L, LUA_GCSETGOAL, 130);
    lua_gc(p.L, LUA_GCSETSTEPMUL, 400);
    lua_callbacks(p.L)->userdata = &p;
    lua_callbacks(p.L)->interrupt = interrupt;
    try {
        luaL_openlibs(p.L);
        install(p, p.L);
        luaL_sandbox(p.L);
        lua_State *thread = lua_newthread(p.L);
        luaL_sandboxthread(thread);
        p.script_thread = lua_ref(p.L, -1);
        lua_pop(p.L, 1);
        lua_newtable(p.L);
        p.modules = lua_ref(p.L, -1);
        lua_pop(p.L, 1);
    } catch (const std::exception &e) {
        say(p, "not loaded: its VM could not be set up: ", e.what());
        return;
    }
    p.running = true;
    if (!load_chunk(p, p.L, p.entry)) {
        stop(p, p.entry + " " + (lua_isstring(p.L, -1) ? lua_tostring(p.L, -1) : "could not be loaded"));
        lua_pop(p.L, 1);
        return;
    }
    if (!call(p, 0, p.entry) && p.running) stop(p, p.entry + " raised an error as it ran");
    fire(p, "load");
    if (p.running) say(p, "", "loaded (" + std::to_string(p.chunks.size()) + " source file(s))");
}

// plugin_vm.cpp Plugin::tick: the timers due, then the tick handlers with the milliseconds since the last tick.
void tick(Plugin &p, double dt_ms) {
    const double now = now_ms();
    std::vector<int> due;
    for (const auto &[id, t] : p.timers)
        if (t.due <= now) due.push_back(id);
    for (const int id : due) {
        if (!p.running) return;
        const auto found = p.timers.find(id);
        if (found == p.timers.end()) continue; // cancelled by an earlier one
        const int function = found->second.function;
        const bool repeat = found->second.every > 0;
        if (repeat) found->second.due = now + found->second.every;
        else p.timers.erase(found);
        lua_getref(p.L, function);
        if (!repeat) lua_unref(p.L, function);
        call(p, 0, "a timer");
    }
    if (p.running) fire_with(p, "tick", [&](lua_State *L) {
        lua_pushnumber(L, dt_ms);
        return 1;
    });
}

void close_stopped() {
    for (auto &p : g_plugins)
        if (!p->running && p->L) {
            save_storage(*p);
            lua_close(p->L);
            p->L = nullptr;
            p->handlers.clear();
            p->timers.clear();
        }
}

void load_all() {
    if (!mm_heap_init()) {
        rs_log("OrbiSkate: plugins: no heap of its own, no plugin (the game's libc heap is too small)");
        return;
    }
    // 4 MiB as the merge's thread: Luau's parser recurses, and a stack overflow kills the game without a log line.
    void *attr = nullptr, *thread = nullptr;
    scePthreadAttrInit(&attr);
    scePthreadAttrSetstacksize(&attr, 4ul << 20);
    const int rc = scePthreadCreate(&thread, &attr, read_packages, nullptr, "plugins");
    scePthreadAttrDestroy(&attr);
    if (rc != 0) {
        rs_log("OrbiSkate: plugins: thread not started (0x%x), no plugin", rc);
        return;
    }
    scePthreadJoin(thread, nullptr);
    g_level = current_level();
    for (auto &p : g_plugins) start(*p);
    close_stopped();
}

// plugin_host.cpp set_level: level_unloading with the one left, then level_loaded with the new one.
void level_tick() {
    auto level = current_level();
    if (level == g_level) return;
    const auto previous = std::exchange(g_level, std::move(level));
    for (auto &p : g_plugins) {
        if (p->running && !previous.empty()) fire(*p, "level_unloading", {previous});
        if (p->running && !g_level.empty()) fire(*p, "level_loaded", {g_level});
    }
}

void stop_all() {
    for (auto &p : g_plugins) p->running = false;
    close_stopped();
}
} // namespace
} // namespace plug

extern "C" void plugins_tick(void) {
    using namespace plug;
    static bool loaded;
    if (!cfg_enabled("plugins")) return;
    try {
        const double now = now_ms();
        if (!loaded) {
            loaded = true;
            g_last_tick = now;
            load_all();
            return;
        }
        const double dt = now - g_last_tick;
        g_last_tick = now;
        // plugin_host.cpp Host::tick: the storage that changed is written every 2 s (unload never comes on the console:
        // the game process ends without a call on its thread).
        static double next_save;
        const bool save = now >= next_save;
        if (save) next_save = now + 2000;
        level_tick();
        game_tick();
        audio_tick();
        for (auto &p : g_plugins) {
            if (p->running) tick(*p, dt);
            if (save) save_storage(*p);
        }
        menu_tick(g_plugins);
        close_stopped();
    } catch (const std::exception &e) {
        rs_log("OrbiSkate: plugins: %.200s, plugins stopped", e.what());
        stop_all();
    } catch (...) {
        rs_log("OrbiSkate: plugins: an unknown error, plugins stopped");
        stop_all();
    }
}
