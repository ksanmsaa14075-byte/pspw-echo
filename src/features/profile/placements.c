// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// log_placements=1: first step of ReSkate's Extension/Objects/local_placements_runtime.cpp, read only. The placement
// manager's message handler (vtable [0]) is hooked to log each message's type and the manager's id -> entity table
// count before and after, to check the PS4 layout before saving or restoring anything (notes/re/objects_placements.md).

#if defined(ADDR_PLACEMENT_MANAGER_VTABLE)
#define RS_MAX_LOGGED 200

typedef void (*message_fn)(uint64_t manager, const void *message);

static Detour g_message_detour;
static volatile int g_message_installed;

// The table count at +0x1c, or -1 when the manager is not the game's placement manager.
static int64_t table_count(uint64_t manager) {
    if (!readable(manager, 0x20, NULL, NULL) || *(const volatile uint64_t *)manager != g_base + ADDR_PLACEMENT_MANAGER_VTABLE)
        return -1;
    uint32_t size = *(const volatile uint32_t *)(manager + 0x18), count = *(const volatile uint32_t *)(manager + 0x1c);
    return size && size <= 65536 && count <= 65536 ? (int64_t)count : -1;
}

static void message_hook(uint64_t manager, const void *message) {
    static volatile int logged;
    int n = __sync_fetch_and_add(&logged, 1);
    uint32_t type = n < RS_MAX_LOGGED ? *(const volatile uint32_t *)((uint64_t)message + 0xc) : 0;
    int64_t before = n < RS_MAX_LOGGED ? table_count(manager) : 0;
    ((message_fn)g_message_detour.StubPtr)(manager, message);
    if (n < RS_MAX_LOGGED)
        rs_log("OrbiSkate: [+%lu ms] placements: message 0x%08x, manager 0x%lx, objects %ld -> %ld", elapsed_ms(), type,
               (unsigned long)manager, (long)before, (long)table_count(manager));
}

void hook_placements(void) {
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x278  (20 bytes, no RIP use)
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x78, 0x02, 0x00, 0x00};
    install_logging_hook("log_placements", "placement_message", &g_message_detour, (void *)message_hook, displaced,
                         sizeof(displaced), &g_message_installed);
}
#else
void hook_placements(void) { rs_log("OrbiSkate: log_placements: no address for this game version"); }
#endif
