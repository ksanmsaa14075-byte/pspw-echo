// SPDX-License-Identifier: GPL-3.0-or-later
// Toolchain check for the mod merge (notes/re/mods_toolchain_cpp.md): the ported ReSkate merge code needs C++
// exceptions, std::filesystem and global constructors inside the plugin. Runs once from plugin_load, file I/O only.
#include "modmerge/modmerge.h"
#include <filesystem>
#include <stdexcept>
#include <string>

extern "C" void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

namespace {
bool g_ctor_ran;
struct CtorProbe {
    std::string text;
    CtorProbe() : text("ctor") { g_ctor_ran = true; }
} g_ctor_probe;
} // namespace

// The linker fills these in from the .init_array output section (link.x names none itself).
extern "C" void (*__init_array_start[])(void) __attribute__((weak));
extern "C" void (*__init_array_end[])(void) __attribute__((weak));

extern "C" void modmerge_init(void) {
    // A PRX loaded by GoldHEN goes through crtprx's _init, which only calls module_start: nothing is known to walk
    // .init_array. If the probe above was not constructed, nobody did, so do it once here.
    const bool loader_ran = g_ctor_ran;
    int n = 0;
    if (!loader_ran && __init_array_start && __init_array_end)
        for (void (**f)(void) = __init_array_start; f < __init_array_end; f++, n++)
            (*f)();
    rs_log("OrbiSkate: modmerge: global constructors %s (%d run here), probe '%s'",
           loader_ran ? "run by the loader" : "not run by the loader", n, g_ctor_probe.text.c_str());
}

extern "C" void modmerge_selftest(void) {
    try {
        try {
            throw std::runtime_error("thrown");
        } catch (const std::runtime_error &e) {
            rs_log("OrbiSkate: modmerge: exception caught ('%s')", e.what());
        }
        namespace fs = std::filesystem;
        std::error_code ec;
        int n = 0;
        for (const auto &e : fs::directory_iterator("/data/OrbiSkate/mods", ec)) {
            if (n++ < 8)
                rs_log("OrbiSkate: modmerge: mods/%s%s", e.path().filename().c_str(), e.is_directory() ? "/" : "");
        }
        rs_log("OrbiSkate: modmerge: filesystem %s, %d entries", ec ? ec.message().c_str() : "ok", n);
        (void)fs::file_size("/data/OrbiSkate/no-such-file"); // throws filesystem_error
    } catch (const std::exception &e) {
        rs_log("OrbiSkate: modmerge: filesystem_error caught ('%.160s')", e.what());
    } catch (...) {
        rs_log("OrbiSkate: modmerge: unknown exception caught");
    }
}
