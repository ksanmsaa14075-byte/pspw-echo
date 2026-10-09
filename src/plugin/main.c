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
#include <string.h>

#include <Common.h>
#include <orbis/libkernel.h>

#include "build/ps4-1.25/addr.h"

#define attr_public __attribute__((visibility("default")))
#define attr_module_hidden __attribute__((weak)) __attribute__((visibility("hidden")))

// Metadata read by the GoldHEN plugin loader.
attr_public const char *g_pluginName = "reskate_ps4";
attr_public const char *g_pluginDesc = "ReSkate PS4";
attr_public const char *g_pluginAuth = "ReSkate PS4 contributors";
attr_public uint32_t g_pluginVersion = 0x00000001;

// Base of the main module (eboot.bin): address of its first segment (PT_LOAD vaddr 0).
static uintptr_t find_main_module_base(void) {
    OrbisKernelModule handles[256];
    size_t count = 0;
    if (sceKernelGetModuleList(handles, sizeof(handles) / sizeof(handles[0]), &count) != 0) {
        klog("ReSkate PS4: sceKernelGetModuleList failed\n");
        return 0;
    }
    for (size_t i = 0; i < count; i++) {
        OrbisKernelModuleInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo(handles[i], &info) != 0)
            continue;
        klog("ReSkate PS4: module %zu '%s' seg0=%p\n", i, info.name, info.segmentInfo[0].address);
        if (strcmp(info.name, "eboot.bin") == 0)
            return (uintptr_t)info.segmentInfo[0].address;
    }
    return 0;
}

int32_t attr_public plugin_load(int32_t argc, const char *argv[]) {
    klog("ReSkate PS4 loaded\n");

    // Read-only: no hook, no memory write.
    uintptr_t base = find_main_module_base();
    if (!base) {
        klog("ReSkate PS4: main module not found\n");
        return 0;
    }
    klog("ReSkate PS4: main module base = 0x%lx\n", (unsigned long)base);

    if (memcmp((const void *)(base + ADDR_SIGNATURE_OFFSET), ADDR_SIGNATURE, sizeof(ADDR_SIGNATURE)) != 0) {
        klog("ReSkate PS4: build non supportée\n");
        return 0;
    }
    klog("ReSkate PS4: build 1.25 détectée\n");

    uint64_t backend_services = *(const volatile uint64_t *)(base + ADDR_ENGINE_BACKEND_SERVICES);
    klog("ReSkate PS4: backend_services = 0x%lx\n", (unsigned long)backend_services);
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
