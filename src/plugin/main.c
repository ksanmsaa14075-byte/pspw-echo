// SPDX-License-Identifier: GPL-3.0-or-later
//
// ReSkate PS4 - GoldHEN plugin porting ReSkate (https://github.com/Dingo-Shenanigans/ReSkate) to skate. on PS4.
// Fan project, not affiliated with or endorsed by Electronic Arts or Full Circle.
//
// This program is free software: you can redistribute it and/or modify it under the terms of the
// GNU General Public License as published by the Free Software Foundation, either version 3 of the
// License, or (at your option) any later version. This program is distributed in the hope that it
// will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
// FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
// You should have received a copy of the GNU General Public License along with this program.
// If not, see <https://www.gnu.org/licenses/>.

#include <stdint.h>

#include <Common.h>

#define attr_public __attribute__((visibility("default")))
#define attr_module_hidden __attribute__((weak)) __attribute__((visibility("hidden")))

// Metadata read by the GoldHEN plugin loader.
attr_public const char *g_pluginName = "reskate_ps4";
attr_public const char *g_pluginDesc = "ReSkate PS4";
attr_public const char *g_pluginAuth = "ReSkate PS4 contributors";
attr_public uint32_t g_pluginVersion = 0x00000001;

int32_t attr_public plugin_load(int32_t argc, const char *argv[]) {
    klog("ReSkate PS4 loaded\n");
    return 0;
}

int32_t attr_public plugin_unload(int32_t argc, const char *argv[]) {
    return 0;
}

int32_t attr_module_hidden module_start(int64_t argc, const void *args) {
    return 0;
}

int32_t attr_module_hidden module_stop(int64_t argc, const void *args) {
    return 0;
}
