// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/coop/net_probe.h"

// coop_probe=1: log-only hook on rs_send_networked_event (notes/re/coop_send_networked_event.md, step T1 of
// notes/coop_challenges_plan.md). Logs the event hash, route, value and type of every networked event the client graphs
// send, then calls the original unchanged. 1.29 only (the site exists only in src/build/ps4-1.29/addr.h).
// SysV: (xmm0 ignored, rdi = 0, rsi = 0, rdx = const Address args[4]).
typedef void (*send_event_fn)(uint64_t, uint64_t, const uint64_t *);
static Detour g_send_event_detour;
static volatile int g_send_event_installed;

static void send_event_hook(uint64_t a, uint64_t b, const uint64_t *args) {
    static volatile uint32_t calls;
    uint32_t n = ++calls;
    if (n <= 300 || n % 100 == 0) {
        uint32_t hash = ~0u, route = ~0u;
        uint64_t type = 0, value = 0, eid_str = 0;
        if (args && readable((uintptr_t)args, 4 * sizeof(uint64_t), NULL, NULL)) {
            uint64_t type_ref = stall_u64(args[0]); // *args[0] = type object T, **T = record, record+0 = hash
            type = type_ref;
            uint64_t record = type_ref != ~0ull ? stall_u64(type_ref) : ~0ull;
            if (record != ~0ull && record)
                hash = (uint32_t)stall_u32(record);
            value = args[1];
            route = (uint32_t)stall_u32(args[2]);
            eid_str = args[3];
        }
        rs_log("OrbiSkate: coop probe: send_networked_event hash 0x%08x route %u value %p type %p", hash, route, (void *)value,
               (void *)type);
        if (route == 1 && eid_str) {
            char eid[64] = {0};
            uint64_t data = stall_u64(eid_str); // String*: first qword = char data
            if (data != ~0ull && data)
                read_cstr(data, eid, sizeof(eid));
            if (eid[0])
                rs_log("OrbiSkate: coop probe: send_networked_event target eid '%s'", eid);
        }
    }
    ((send_event_fn)g_send_event_detour.StubPtr)(a, b, args);
}

void hook_coop_net_probe(void) {
    // push rbp; mov rbp,rsp; push r15,r14,r12,rbx; sub rsp,0x80  (18 bytes, no RIP use)
    static const uint8_t displaced[18] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                          0x54, 0x53, 0x48, 0x81, 0xec, 0x80, 0x00, 0x00, 0x00};
    install_logging_hook("coop_probe", "send_networked_event", &g_send_event_detour, (void *)send_event_hook, displaced,
                         sizeof(displaced), &g_send_event_installed);
}
