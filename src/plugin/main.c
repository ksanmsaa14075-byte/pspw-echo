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

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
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

#define RS_LOG_DIR "/data/ReSkate"
#define RS_LOG_FILE RS_LOG_DIR "/reskate_ps4.log"
// FreeBSD open flags.
#define RS_O_WRONLY 0x0001
#define RS_O_APPEND 0x0008
#define RS_O_CREAT 0x0200

// Log to klog and append to RS_LOG_FILE (klog loses lines; the file does not).
static void rs_log(const char *fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line) - 1, fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    if (n > (int)sizeof(line) - 2)
        n = sizeof(line) - 2;
    line[n++] = '\n';
    line[n] = 0;
    klog("%s", line);

    sceKernelMkdir(RS_LOG_DIR, 0777);
    int32_t fd = sceKernelOpen(RS_LOG_FILE, RS_O_WRONLY | RS_O_APPEND | RS_O_CREAT, 0666);
    if (fd >= 0) {
        sceKernelWrite(fd, line, (size_t)n);
        sceKernelClose(fd);
    }
}

static void rs_notify(const char *text) {
    static OrbisNotificationRequest req; // zeroed, 3 KiB: not on the stack
    memset(&req, 0, sizeof(req));
    req.type = NotificationRequest;
    req.targetId = -1;
    strncpy(req.message, text, sizeof(req.message) - 1);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

// Base of the main module (eboot.bin): address of its first segment (PT_LOAD vaddr 0).
static uintptr_t find_main_module_base(void) {
    OrbisKernelModule handles[256];
    size_t count = 0;
    if (sceKernelGetModuleList(handles, sizeof(handles) / sizeof(handles[0]), &count) != 0) {
        rs_log("ReSkate PS4: sceKernelGetModuleList failed");
        return 0;
    }
    for (size_t i = 0; i < count; i++) {
        OrbisKernelModuleInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo(handles[i], &info) != 0)
            continue;
        rs_log("ReSkate PS4: module %zu '%s' seg0=%p", i, info.name, info.segmentInfo[0].address);
        if (strcmp(info.name, "eboot.bin") == 0)
            return (uintptr_t)info.segmentInfo[0].address;
    }
    return 0;
}

int32_t attr_public plugin_load(int32_t argc, const char *argv[]) {
    rs_log("ReSkate PS4 loaded (plugin_load called)");

    // Read-only on the game: no hook, no memory write.
    uintptr_t base = find_main_module_base();
    if (!base) {
        rs_log("ReSkate PS4: main module not found");
        return 0;
    }
    rs_log("ReSkate PS4: main module base = 0x%lx", (unsigned long)base);

    const uint8_t *sig = (const uint8_t *)(base + ADDR_SIGNATURE_OFFSET);
    if (memcmp(sig, ADDR_SIGNATURE, sizeof(ADDR_SIGNATURE)) != 0) {
        rs_log("ReSkate PS4: build non supportée (signature at 0x%lx: %02x %02x %02x %02x ...)",
               (unsigned long)(uintptr_t)sig, sig[0], sig[1], sig[2], sig[3]);
        return 0;
    }
    rs_log("ReSkate PS4: build 1.25 détectée (signature OK)");

    uint64_t backend_services = *(const volatile uint64_t *)(base + ADDR_ENGINE_BACKEND_SERVICES);
    rs_log("ReSkate PS4: backend_services = 0x%lx", (unsigned long)backend_services);

    // Reached only if the module was found, the signature matched and the read worked.
    rs_notify("ReSkate Loaded");
    rs_log("ReSkate PS4: ReSkate Loaded (notification sent)");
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
