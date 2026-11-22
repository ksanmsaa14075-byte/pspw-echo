// SPDX-License-Identifier: GPL-3.0-or-later
// Luau plugins: port of the base of ReSkate's Extension/Plugins. An enabled mod with a reskate-plugin.json
// ({"api":1,"entry":"plugin/main.lua","side":"client"}) runs its entry in a sandboxed Luau VM of its own (vendored
// Luau, MIT, reference/ReSkate/External/luau), as plugin_vm.cpp does: luaL_openlibs, luaL_sandbox, a sandboxed script
// thread, the time limits (100 ms said, 1000 ms stopped) checked at Luau's interrupts, a memory limit.
//
// API (plugin_api.cpp's base set, the parts that need no game function): reskate.api_version / id / side,
// reskate.Enums.Side / Event / LogLevel, reskate.log, reskate.on ("load" and "tick" are fired; the other ReSkate
// events are taken and never fired), reskate.time.now / after / every / cancel, print, require. The rest of ReSkate's
// API (skater, world, ui, storage, files, net, session ...) needs game functions or services not found on PS4 yet:
// a plugin reaching for it gets Lua's "attempt to index nil" and is reported.
//
// Every source file of the package is read and compiled once, on a thread with a stack of its own (the parser
// recurses), before the first tick; the VMs only run on the game thread (client tick). No permission is granted:
// none of the base API needs one. No exception leaves plugins_tick.
#include "features/plugins/plugins.h"
#include "features/mods/enabled.h"
#include "modmerge/vfs/io.h"
#include "../../../Launcher/src/json.h"
#include "lua.h"
#include "luacode.h"
#include "lualib.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <new>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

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

namespace {
constexpr int kApi = 1;
constexpr std::size_t kManifestBytes = 64u << 10, kSourceBytes = 1u << 20, kMostSources = 512;
// ponytail: 32 MiB a VM (ReSkate 512 MB) out of the plugin's 96 MiB heap the merge also uses; raise it with the heap.
constexpr std::size_t kMemory = 32u << 20, kHandlers = 256, kTimers = 1024;
constexpr double kCallMs = 100, kHangMs = 1000;
constexpr int kErrors = 5; // more errors than this in 10 s stop the plugin (ReSkate Limits)
constexpr double kErrorWindowMs = 10'000;

// plugin_api.cpp events: every name ReSkate knows, so a plugin's handlers for the others do not fail its load.
constexpr const char *kEvents[] = {
    "load", "unload", "tick", "level_loaded", "level_unloading", "trick_started", "trick_landed", "line_broken", "draw",
    "player_joined", "player_left", "message", "skater_state", "bail", "chat", "track_changed", "throwdown", "action",
    "screen_closed", "board_landed", "body_hit", "bail_end", "physics_step", "launch", "trick_notes", "throwdown_ui",
    "touch", "touch_end", "camera_cycle", "poll_answer", "poll_closed", "favorites_changed", "menu_changed"};
constexpr const char *kFired[] = {"load", "tick"};
constexpr const char *kLogLevels[] = {"info", "warn", "error"};

double now_ms() { return static_cast<double>(sceKernelGetProcessTime()) / 1000.0; }

std::string lower(std::string s) {
    for (auto &c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return s;
}

bool ends_with_lua(const std::string &path) {
    const auto l = lower(path);
    return l.ends_with(".lua") || l.ends_with(".luau");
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

struct Timer {
    double due, every;
    int function;
};

struct Chunk {
    std::string name, bytecode; // name as the package spells it
};

struct Plugin {
    std::string id, directory, entry, code_root;
    std::map<std::string, Chunk> chunks; // lowercase path in the package
    lua_State *L = nullptr;
    bool running = false, halted = false, over_memory = false, timed = false;
    std::size_t memory = 0;
    double deadline = 0;
    unsigned interrupts = 0;
    int script_thread = 0, modules = 0, next_timer = 1;
    std::map<std::string, std::vector<int>> handlers;
    std::map<int, Timer> timers;
    std::set<std::string> loading_modules, told_events;
    std::vector<double> errors;
};

std::vector<std::unique_ptr<Plugin>> g_plugins;
double g_last_tick;

void say(const Plugin &p, const char *level, const std::string &text) {
    rs_log("OrbiSkate: plugin %s: %s%.600s", p.id.c_str(), level, text.c_str());
}

// --- reading the packages (worker thread) ---------------------------------------------------------------------------

// plugin_manifest.cpp parse_manifest, without the permissions' own rules: none is granted here.
void read_manifest(Plugin &p, const std::string &text) {
    Json json;
    if (!JsonParser::parse(text, json) || json.type != Json::Obj) throw std::runtime_error("reskate-plugin.json is not a JSON object");
    const Json *api = json.get("api"), *entry = json.get("entry"), *side = json.get("side"), *permissions = json.get("permissions");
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
    if (permissions && permissions->type == Json::Arr && !permissions->arr.empty())
        say(p, "warn: ", "asks for " + std::to_string(permissions->arr.size()) +
                         " permission(s): none is granted, the APIs they open are not in OrbiSkate yet");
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
            read_manifest(*p, read_text(directory + "/reskate-plugin.json", kManifestBytes));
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

Plugin &plugin_of(lua_State *L) {
    auto &p = *static_cast<Plugin *>(lua_callbacks(L)->userdata);
    if (p.halted) luaL_error(L, "the plugin was stopped");
    return p;
}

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

void fire(Plugin &p, const char *event, double *number) {
    const auto found = p.handlers.find(event);
    if (found == p.handlers.end()) return;
    const auto handlers = found->second; // a handler may add others
    for (const int handler : handlers) {
        if (!p.running) return;
        lua_getref(p.L, handler);
        if (number) lua_pushnumber(p.L, *number);
        call(p, number ? 1 : 0, std::string("the ") + event + " handler");
    }
}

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

std::string text_of(lua_State *L, int index) {
    std::size_t length = 0;
    const char *text = luaL_tolstring(L, index, &length);
    std::string result(text, length);
    lua_pop(L, 1);
    return result;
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
    if (std::none_of(std::begin(kEvents), std::end(kEvents), [&](const char *e) { return event == e; }))
        luaL_error(L, "there is no event \"%s\" in this ReSkate", event.c_str());
    if (std::none_of(std::begin(kFired), std::end(kFired), [&](const char *e) { return event == e; }) &&
        p.told_events.insert(event).second)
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

void set_functions(lua_State *L, std::initializer_list<std::pair<const char *, lua_CFunction>> functions) {
    for (const auto &[name, function] : functions) {
        lua_pushcfunction(L, function, name);
        lua_setfield(L, -2, name);
    }
}

template <std::size_t N> void push_enum(lua_State *L, const char *name, const char *const (&words)[N]) {
    lua_createtable(L, 0, static_cast<int>(N));
    for (const char *w : words) {
        lua_pushstring(L, w);
        lua_setfield(L, -2, w);
    }
    lua_setreadonly(L, -1, true);
    lua_setfield(L, -2, name);
}

// plugin_api.cpp Api::install, the base set.
void install(Plugin &p, lua_State *L) {
    lua_createtable(L, 0, 8);
    lua_pushinteger(L, kApi);
    lua_setfield(L, -2, "api_version");
    lua_pushlstring(L, p.id.data(), p.id.size());
    lua_setfield(L, -2, "id");
    lua_pushstring(L, "client");
    lua_setfield(L, -2, "side");
    static constexpr const char *sides[] = {"client", "server", "both"};
    lua_createtable(L, 0, 3);
    push_enum(L, "Side", sides);
    push_enum(L, "Event", kEvents);
    push_enum(L, "LogLevel", kLogLevels);
    lua_setreadonly(L, -1, true);
    lua_setfield(L, -2, "Enums");
    set_functions(L, {{"log", api_log}, {"on", api_on}});
    lua_createtable(L, 0, 4);
    set_functions(L, {{"now", api_now}, {"after", api_after}, {"every", api_every}, {"cancel", api_cancel}});
    lua_setreadonly(L, -1, true);
    lua_setfield(L, -2, "time");
    lua_setreadonly(L, -1, true);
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
    fire(p, "load", nullptr);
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
    if (p.running) fire(p, "tick", &dt_ms);
}

void close_stopped() {
    for (auto &p : g_plugins)
        if (!p->running && p->L) {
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
    for (auto &p : g_plugins) start(*p);
    close_stopped();
}
} // namespace

extern "C" void plugins_tick(void) {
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
        for (auto &p : g_plugins)
            if (p->running) tick(*p, dt);
        close_stopped();
    } catch (const std::exception &e) {
        rs_log("OrbiSkate: plugins: %.200s, plugins stopped", e.what());
        for (auto &p : g_plugins) p->running = false;
        close_stopped();
    } catch (...) {
        rs_log("OrbiSkate: plugins: an unknown error, plugins stopped");
        for (auto &p : g_plugins) p->running = false;
        close_stopped();
    }
}
