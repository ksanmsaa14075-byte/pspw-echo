// SPDX-License-Identifier: GPL-3.0-or-later
// Host check of the plugin host (make plugins-test): a mods folder in /tmp with one plugin that requires a module, logs,
// sets a timer and a tick handler, one that never returns, one that errors, one that is disabled; the log is checked.
#include "modmerge/vfs/io.h"
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <pthread.h>
#include <string>

namespace fs = std::filesystem;
static std::string g_log;

std::vector<std::byte> mm::read_file(const std::string &path, std::uint64_t, std::uint64_t) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path);
    std::string c((std::istreambuf_iterator<char>(in)), {});
    std::vector<std::byte> b(c.size());
    std::memcpy(b.data(), c.data(), c.size());
    return b;
}
bool mm::file_exists(const std::string &path) { return fs::exists(path); }

extern "C" {
void rs_log(const char *fmt, ...) {
    char line[2048];
    va_list a;
    va_start(a, fmt);
    vsnprintf(line, sizeof line, fmt, a);
    va_end(a);
    std::puts(line);
    g_log += line;
    g_log += '\n';
}
int cfg_enabled(const char *) { return 1; }
uint64_t sceKernelGetProcessTime(void) {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<uint64_t>(t.tv_sec) * 1000000 + static_cast<uint64_t>(t.tv_nsec) / 1000;
}
bool mm_heap_init(void) { return true; }
int scePthreadAttrInit(void **) { return 0; }
int scePthreadAttrSetstacksize(void **, unsigned long) { return 0; }
int scePthreadAttrDestroy(void **) { return 0; }
int scePthreadCreate(void **thread, void **, void *(*fn)(void *), void *arg, const char *) {
    return pthread_create(reinterpret_cast<pthread_t *>(thread), nullptr, fn, arg);
}
int scePthreadJoin(void *thread, void **ret) { return pthread_join(reinterpret_cast<pthread_t>(thread), ret); }
void plugins_tick(void);
}

static void put(const std::string &path, const std::string &text) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream(path) << text;
}

int main() {
    const std::string m = RS_MODS_DIR;
    fs::remove_all(m);
    put(m + "/mods.json", R"({"schema":1,"mods":[{"name":"Good","enabled":true},{"name":"Hang"},{"name":"Bad"},{"name":"Off","enabled":false}]})");
    put(m + "/Good/reskate-plugin.json", R"({"api":1,"entry":"plugin/main.lua","permissions":["console"]})");
    put(m + "/Good/plugin/util/greet.luau", "return { hello = function(n) return 'hello ' .. n end }");
    put(m + "/Good/plugin/main.lua", R"(
local greet = require("util/greet")
assert(require("./util/greet") == greet)
print(greet.hello(reskate.id), reskate.api_version, reskate.Enums.Event.tick)
local ticks, fired = 0, false
reskate.on("load", function() reskate.log("on load") end)
reskate.on("draw", function() end)
reskate.time.after(0, function() fired = true; reskate.log("timer fired", "warn") end)
reskate.on("tick", function(dt) ticks += 1; if ticks == 2 then reskate.log("two ticks, timer " .. tostring(fired)) end end)
assert(not pcall(function() reskate.id = "x" end))
assert(os == nil or os.execute == nil)
)");
    put(m + "/Hang/reskate-plugin.json", R"({"api":1,"entry":"main.luau"})");
    put(m + "/Hang/main.luau", "reskate.on('tick', function() while true do end end)");
    put(m + "/Bad/reskate-plugin.json", R"({"api":2,"entry":"main.lua"})");
    put(m + "/Off/reskate-plugin.json", R"({"api":1,"entry":"main.lua"})");
    put(m + "/Off/main.lua", "print('must not run')");
    for (int i = 0; i < 4; i++) plugins_tick();
    const auto has = [](const char *s) { return g_log.find(s) != std::string::npos; };
    assert(has("plugin Good: hello Good\t1\ttick"));
    assert(has("plugin Good: on load"));
    assert(has("plugin Good: warn: the draw event is not in OrbiSkate yet"));
    assert(has("plugin Good: warn: timer fired"));
    assert(has("plugin Good: two ticks, timer true"));
    assert(has("plugin Good: loaded (2 source file(s))"));
    assert(has("plugin Hang: stopped: the tick handler ran longer than 1000 ms"));
    assert(has("plugin Bad: not loaded: written for plugin API 2"));
    assert(!has("must not run"));
    fs::remove_all(m);
    std::puts("plugins_test: ok");
}
