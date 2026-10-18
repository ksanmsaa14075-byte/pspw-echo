// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#include <orbis/_types/net.h>

// ea_block=1: ReSkate Extension/Boot/ea_service_block.cpp. A name lookup for ea.com, tnt-ea.com or any sub-domain
// (ASCII case and a trailing dot ignored) fails like a missing name: the game's only resolver call (DirtySock, through
// the sceNetResolverStartNtoa import) gets the real resolver's answer for "invalid." (RFC 6761: never exists), so no
// error code is made up, and the address 0.0.0.0 whatever that answer. Everything else resolves normally. notes/re/boot_ea_block.md

#if defined(ADDR_RESOLVER_NTOA_SLOT)
typedef int32_t (*resolver_ntoa_fn)(OrbisNetId, const char *, OrbisNetInAddr *, int32_t, int32_t, int32_t);
static resolver_ntoa_fn g_resolver_ntoa;

static int ends_with_domain(const char *host, size_t len, const char *domain) {
    size_t d = strlen(domain);
    if (len < d || (len > d && host[len - d - 1] != '.'))
        return 0;
    for (size_t i = 0; i < d; i++) {
        char c = host[len - d + i];
        if ((c >= 'A' && c <= 'Z' ? c + 32 : c) != domain[i])
            return 0;
    }
    return 1;
}

static int ea_host(const char *host) {
    size_t len = host ? strnlen(host, 256) : 0;
    if (len && host[len - 1] == '.')
        len--;
    return len && (ends_with_domain(host, len, "ea.com") || ends_with_domain(host, len, "tnt-ea.com"));
}

static int32_t resolver_ntoa_hook(OrbisNetId rid, const char *host, OrbisNetInAddr *addr, int32_t timeout, int32_t retry,
                                  int32_t flags) {
    if (ea_host(host)) {
        static volatile uint32_t logged;
        int32_t r = g_resolver_ntoa(rid, "invalid.", addr, timeout, retry, flags);
        if (addr) // a resolver that still answers for "invalid." (seen offline: 0) gets 0.0.0.0, never reachable
            memset(addr, 0, sizeof(*addr));
        if (__sync_fetch_and_add(&logged, 1) < 16)
            rs_log("OrbiSkate: ea_block: lookup of '%.64s' refused (0x%x)", host, (unsigned)r);
        return r;
    }
    return g_resolver_ntoa(rid, host, addr, timeout, retry, flags);
}

void patch_ea_block(void) {
    uint64_t slot = g_base + ADDR_RESOLVER_NTOA_SLOT, target = stall_u64(slot);
    // The thunk `jmp [slot]` proves the slot is the import; its value must lie outside the eboot (libSceNet).
    if (!cfg_enabled("ea_block") || !checked_function("resolver_ntoa_thunk") || !target ||
        (target >= g_base && target < g_base + ADDR_TEXT_SIZE)) {
        rs_log("OrbiSkate: ea_block: disabled or resolver import not as expected (0x%lx), nothing patched",
               (unsigned long)target);
        return;
    }
    g_resolver_ntoa = (resolver_ntoa_fn)target;
    uint64_t hook = (uint64_t)resolver_ntoa_hook;
    apply_patch("ea_block", "ea_block", slot, (const uint8_t *)&target, 8, slot, (const uint8_t *)&hook, 8);
}
#else
void patch_ea_block(void) { rs_log("OrbiSkate: ea_block: no address for this game version"); }
#endif
