// SPDX-License-Identifier: GPL-3.0-or-later
// Host check of the plugin host (make plugins-test): a mods folder in /tmp with one plugin that requires a module, logs,
// sets a timer and a tick handler, one that never returns, one that errors, one that is disabled; the log is checked.
// The game is faked: the level is g_level, which the test changes between ticks.
#include "features/plugins/host.h"
#include "modmerge/vfs/io.h"
#include "modmerge/vfs/variants.h"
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
static std::string g_log, g_level;

std::string plug::current_level() { return g_level; }
void plug::install_game(Plugin &, lua_State *) {}
void plug::game_tick() {}
void plug::install_audio(lua_State *) {}
void plug::audio_tick() {}

std::vector<std::byte> mm::read_file(const std::string &path, std::uint64_t, std::uint64_t) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path);
    std::string c((std::istreambuf_iterator<char>(in)), {});
    std::vector<std::byte> b(c.size());
    std::memcpy(b.data(), c.data(), c.size());
    return b;
}
bool mm::file_exists(const std::string &path) { return fs::exists(path); }
void mm::write_file(const std::string &path, std::span<const std::byte> data) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!out) throw std::runtime_error("cannot write " + path);
}

void mm::log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    std::vprintf(fmt, a);
    va_end(a);
    std::puts("");
}

static int g_applies;
extern "C" {
bool mods_busy(void) { return false; }
void mods_request_apply(bool) { ++g_applies; }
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
#include "features/plugins/plugins.h"

static void put(const std::string &path, const std::string &text) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream(path) << text;
}

int main() {
    const std::string m = RS_MODS_DIR;
    fs::remove_all(m);
    fs::remove_all(RS_PLUGIN_DATA);
    fs::remove(RS_VARIANTS_FILE);
    put(m + "/mods.json", R"({"schema":1,"mods":[{"name":"Good","enabled":true},{"name":"Hang"},{"name":"Bad"},{"name":"Off","enabled":false},{"name":"Typo"},{"name":"Decks"},{"name":"Skins"},{"name":"Loud"}]})");
    put(m + "/Good/reskate-plugin.json", R"({"api":1,"entry":"plugin/main.lua","permissions":["console","overlay","storage","files","menu"]})");
    put(m + "/Good/plugin/util/greet.luau", "return { hello = function(n) return 'hello ' .. n end }");
    put(m + "/Good/plugin/main.lua", R"lua(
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
assert(reskate.Enums.Key.Enter == "Enter" and reskate.Enums.Throwdown.spot_battle == "spot_battle")
assert(not pcall(reskate.on, "chat", function() end)) -- chat.read is not granted
local none, why = reskate.vehicles.take()
assert(none == nil and why == "reskate.vehicles.take is not in OrbiSkate (PS4)")
reskate.vehicles.take()
assert(not pcall(function() reskate.vehicles.take = nil end))
assert(reskate.level.current() == nil)
local j = reskate.json.decode(reskate.json.encode({a = {1, 2, 3}, b = "x", c = true}))
assert(j.a[3] == 3 and j.b == "x" and j.c == true)
assert(reskate.json.encode({1, 2}) == "[1,2]")
assert(reskate.hash.sha256("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
assert(reskate.hash.crc32("123456789") == 3421780262)
assert(reskate.storage.get("runs") == nil)
reskate.storage.set("best", {score = 12})
assert(reskate.storage.add("runs") == 1 and reskate.storage.add("runs", 2) == 3)
assert(reskate.storage.get("best").score == 12 and #reskate.storage.keys() == 2)
assert(not pcall(reskate.storage.set, "big", string.rep("x", 2 * 1024 * 1024)))
assert(reskate.package.read("plugin/util/greet.luau"):find("hello") and reskate.package.read("none.txt") == nil)
assert(not pcall(reskate.package.read, "../x"))
assert(reskate.package.list("plugin")[1] == "main.lua")
assert(reskate.files.write("notes/a.txt", "hi") == true and reskate.files.read("notes/a.txt") == "hi")
assert(reskate.files.list()[1] == "notes/" and reskate.files.list("notes")[1] == "a.txt")
assert(reskate.files.info("notes/a.txt").size == 2 and reskate.files.hash("notes/a.txt") == reskate.hash.sha256("hi"))
assert(reskate.files.copy("notes/a.txt", "b.txt") and reskate.files.move("b.txt", "c.txt") and reskate.files.read("c.txt") == "hi")
assert(reskate.files.remove("notes") == false and reskate.files.remove("c.txt") == true)
local none, why = reskate.files.read("c.txt")
assert(none == nil and why == "not found")
assert(not pcall(reskate.files.read, "../escape") and not pcall(reskate.files.read, "x:y"))
reskate.on("level_loaded", function(name) reskate.log("in " .. name .. " " .. reskate.level.current().name) end)
reskate.on("level_unloading", function(name) reskate.log("leaving " .. name) end)
local on = false
reskate.menu.page("Good page", function(ui)
    ui:card("CARD", "sub")
    on = ui:toggle("on", "Switch", on, "help")
    if ui:button("go", "Go") then reskate.log("pressed, on " .. tostring(on)) end
    assert(ui:slider("s", "Slider", 3, 0, 5) == 3 and ui:tabs("t", {"a", "b"}) == 1)
end)
assert(not pcall(reskate.menu.page, "Again", function() end))
)lua");
    put(m + "/Hang/reskate-plugin.json", R"({"api":1,"entry":"main.luau"})");
    put(m + "/Hang/main.luau", "reskate.on('tick', function() while true do end end)");
    put(m + "/Loud/reskate-plugin.json", R"({"api":1,"entry":"main.luau","permissions":["console"]})");
    put(m + "/Loud/main.luau", "reskate.on('tick', function() reskate.log('same', 'warn') end)");
    put(m + "/Bad/reskate-plugin.json", R"({"api":2,"entry":"main.lua"})");
    put(m + "/Off/reskate-plugin.json", R"({"api":1,"entry":"main.lua"})");
    put(m + "/Off/main.lua", "print('must not run')");
    put(m + "/Typo/reskate-plugin.json", R"({"api":1,"entry":"main.lua","permissions":["consol"]})");
    put(m + "/Typo/main.lua", "print('must not run')");
    // Variants (modmerge/vfs/variants.h): Decks is a plugin with two, Skins declares some and runs no code, Other's
    // layout lists the bundle Decks' variants displace.
    put(m + "/Decks/reskate-plugin.json", R"({"api":1,"entry":"main.lua","permissions":["variants"],
        "variants":{"folder":"Decks","order":["wide"],"displaces":["Win32/Decks/Shared"]}})");
    put(m + "/Decks/Decks/standard/layout.toc", "toc");
    put(m + "/Decks/Decks/Wide/layout.toc", "toc");
    put(m + "/Decks/Decks/notes/readme.txt", "no layout.toc: no variant");
    put(m + "/Decks/main.lua", R"lua(
local v = reskate.package.variants()
assert(#v.list == 2 and v.list[1] == "wide" and v.list[2] == "standard" and v.chosen == nil and v.in_play == nil)
local no, why = reskate.package.choose("narrow")
assert(no == false and why == "its mod has no variant narrow")
assert(reskate.package.choose("standard", {now = false}) == true and reskate.package.variants().chosen == "standard")
assert(reskate.package.choose("Standard") == true)
reskate.log("variants ok")
)lua");
    put(m + "/Skins/reskate-plugin.json", R"({"variants":{"folder":"skins"}})");
    put(m + "/Other/Win32/levels.toc", "..win32/decks/shared..");
    put(m + "/Plain/layout.toc", "toc");
    for (int i = 0; i < 4; i++) {
        g_level = i == 2 ? "Levels/Park" : i == 3 ? "Levels/Other" : "";
        plugins_tick();
    }
    // The page: asked, built on the next tick; a toggle switched and a button pressed there reach the run after.
    int plugin[4];
    char titles[4][32];
    assert(plugins_pages(plugin, titles, 4) == 1 && !std::strcmp(titles[0], "Good page"));
    RsPageWidget w[RS_PAGE_WIDGETS];
    assert(plugins_page(plugin[0], w, RS_PAGE_WIDGETS) == -1);
    plugins_tick();
    assert(plugins_page(plugin[0], w, RS_PAGE_WIDGETS) == 3 && w[0].kind == RS_PW_CARD && !std::strcmp(w[0].help, "sub"));
    assert(w[1].kind == RS_PW_TOGGLE && !w[1].on && !std::strcmp(w[1].id, "on") && w[2].kind == RS_PW_BUTTON);
    plugins_page_act("on", 1);
    plugins_page_act("go", 1);
    plugins_tick();
    assert(plugins_page(plugin[0], w, RS_PAGE_WIDGETS) == 3 && w[1].on);
    const auto has = [](const char *s) { return g_log.find(s) != std::string::npos; };
    assert(has("plugin Good: pressed, on true") && has("plugin Good: warn: ui:slider is not shown on OrbiSkate (PS4) yet"));
    assert(has("plugin Good: hello Good\t1\ttick"));
    assert(has("plugin Good: on load"));
    assert(has("plugin Good: warn: the draw event is not in OrbiSkate yet"));
    assert(has("plugin Good: warn: timer fired"));
    assert(has("plugin Good: two ticks, timer true"));
    assert(has("plugin Good: loaded (2 source file(s))"));
    assert(has("plugin Hang: stopped: the tick handler ran longer than 1000 ms"));
    assert(has("plugin Bad: not loaded: written for plugin API 2"));
    assert(!has("must not run"));
    assert(has("plugin Typo: not loaded: unknown permission \"consol\""));
    assert(has("plugin Good: warn: reskate.vehicles.take is not in OrbiSkate (PS4): it returns nil"));
    assert(g_log.find("reskate.vehicles.take is not") == g_log.rfind("reskate.vehicles.take is not")); // once
    assert(has("plugin Good: in Levels/Park Levels/Park"));
    assert(has("plugin Good: leaving Levels/Park"));
    assert(has("plugin Good: in Levels/Other Levels/Other"));
    // the same line each tick (3 ticks once loaded): logged the 1st and 2nd time, not the 3rd (4th, 8th... next)
    assert(has("plugin Loud: warn: same\n") && has("plugin Loud: warn: same (2 times)\n") && !has("(3 times)"));
    assert(has("plugin Decks: variants ok") && !has("plugin Skins") && g_applies == 1);
    const auto load = mm::vfs::with_variants(m, {"Good", "Decks", "Other", "Plain"});
    assert((load == std::vector<std::string>{"Decks/Decks/standard", "Good", "Decks", "Plain"}));
    assert(mm::vfs::variant_in_play("decks") == "standard");
    mm::vfs::save_variant("Decks", "nope-gone");
    assert(mm::vfs::with_variants(m, {"Decks"}).front() == "Decks/Decks/Wide"); // a choice not installed: "order" first
    std::ifstream stored(RS_PLUGIN_DATA "/Good/storage.json");
    assert(std::string((std::istreambuf_iterator<char>(stored)), {}) == R"({"best":{"score":12},"runs":3})");
    fs::remove_all(m);
    fs::remove_all(RS_PLUGIN_DATA);
    fs::remove(RS_VARIANTS_FILE);
    std::puts("plugins_test: ok");
}
