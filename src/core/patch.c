// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// Read-only check of every patch site: logs match/mismatch, writes nothing.
void verify_sites(void) {
    size_t ok = 0, total = sizeof(ADDR_SITES) / sizeof(ADDR_SITES[0]);
    for (size_t i = 0; i < total; i++) {
        const AddrSite *site = &ADDR_SITES[i];
        uintptr_t addr = g_base + site->offset;
        if (!readable(addr, site->length, NULL, NULL)) {
            rs_log("OrbiSkate: site %s at 0x%lx: NOT READABLE", site->name, (unsigned long)addr);
        } else if (memcmp((const void *)addr, site->bytes, site->length) != 0) {
            const uint8_t *b = (const uint8_t *)addr;
            rs_log("OrbiSkate: site %s at 0x%lx: MISMATCH (got %02x %02x %02x %02x %02x %02x ...)", site->name,
                   (unsigned long)addr, b[0], b[1], b[2], b[3], b[4], b[5]);
        } else {
            rs_log("OrbiSkate: site %s at 0x%lx: bytes OK (%u)", site->name, (unsigned long)addr, site->length);
            ok++;
        }
    }
    rs_log("OrbiSkate: %zu/%zu patch sites verified (dry run, nothing patched)", ok, total);
}

#define RS_PAGE_SIZE 0x4000u // PS4 page size; every patch below lies inside one page

// Opt-in code patch: needs config key `key`, verifies `expected` in memory, writes `patch` at `target` (RWX during the write,
// original protection restored), reads it back. Any mismatch: nothing is written. key NULL: the caller already decided.
void apply_patch(const char *name, const char *key, uintptr_t target, const uint8_t *expected,
                        size_t expected_len, uintptr_t expected_at, const uint8_t *patch, size_t patch_len) {
    if (key && !cfg_enabled(key)) {
        rs_log("OrbiSkate: %s disabled (%s=0)", name, key);
        return;
    }

    void *region_start = NULL, *region_end = NULL;
    int32_t orig_prot = 0;
    if (sceKernelQueryMemoryProtection((void *)target, &region_start, &region_end, &orig_prot) != 0 ||
        !readable(expected_at, expected_len, NULL, NULL)) {
        rs_log("OrbiSkate: %s: 0x%lx not readable, nothing patched", name, (unsigned long)target);
        return;
    }
    if (memcmp((const void *)expected_at, expected, expected_len) != 0) {
        const uint8_t *b = (const uint8_t *)expected_at;
        rs_log("OrbiSkate: %s: bytes at 0x%lx MISMATCH (got %02x %02x %02x %02x %02x %02x ...), nothing patched", name,
               (unsigned long)expected_at, b[0], b[1], b[2], b[3], b[4], b[5]);
        return;
    }
    uintptr_t page = target & ~(uintptr_t)(RS_PAGE_SIZE - 1);
    rs_log("OrbiSkate: %s: target 0x%lx, page 0x%lx, original protection 0x%x", name, (unsigned long)target,
           (unsigned long)page, orig_prot);
    // Code pages become RWX for the write, data pages (native tables in SCE_RELRO) only RW.
    int32_t r1 = sceKernelMprotect((void *)page, RS_PAGE_SIZE,
                                   (orig_prot & VM_PROT_EXECUTE) ? VM_PROT_ALL : VM_PROT_READ | VM_PROT_WRITE);
    if (r1 != 0) {
        rs_log("OrbiSkate: %s: mprotect(writable) failed 0x%x, nothing patched", name, r1);
        return;
    }
    memcpy((void *)target, patch, patch_len);
    int32_t r2 = sceKernelMprotect((void *)page, RS_PAGE_SIZE, orig_prot);
    rs_log("OrbiSkate: %s: written, mprotect restore = 0x%x, read back %s", name, r2,
           memcmp((const void *)target, patch, patch_len) == 0 ? "matches" : "DIFFERS");
}

const AddrSite *find_site(const char *name) {
    for (size_t i = 0; i < sizeof(ADDR_SITES) / sizeof(ADDR_SITES[0]); i++)
        if (strcmp(ADDR_SITES[i].name, name) == 0)
            return &ADDR_SITES[i];
    return NULL;
}

// Returns the function at `site` if its bytes match, else 0.
uint64_t checked_site(const AddrSite *site, const char *name) {
    uintptr_t at = site ? g_base + site->offset : 0;
    if (!site || !readable(at, site->length, NULL, NULL) || memcmp((const void *)at, site->bytes, site->length) != 0) {
        rs_log("OrbiSkate: %s: no address or bytes MISMATCH", name);
        return 0;
    }
    return at;
}

uint64_t checked_function(const char *name) { return checked_site(find_site(name), name); }

// Opt-in logging hook with the SDK Detour (14-byte absolute jump). The SDK copies the displaced instructions without
// relocating them, so they must be free of RIP-relative operands (checked against `displaced` below).
void install_logging_hook(const char *name, const char *site_name, Detour *det, void *hook,
                                 const uint8_t *displaced, size_t displaced_len, volatile int *installed) {
    if (!cfg_enabled(name)) {
        rs_log("OrbiSkate: %s disabled (%s=0)", name, name);
        return;
    }
    const AddrSite *site = find_site(site_name);
    if (!site) {
        rs_log("OrbiSkate: %s: no '%s' address for this game version, nothing hooked", name, site_name);
        return;
    }
    uintptr_t at = g_base + site->offset;
    if (!readable(at, site->length, NULL, NULL) || memcmp((const void *)at, site->bytes, site->length) != 0) {
        rs_log("OrbiSkate: %s: bytes at 0x%lx MISMATCH, nothing hooked", name, (unsigned long)at);
        return;
    }
    if (memcmp((const void *)at, displaced, displaced_len) != 0) {
        rs_log("OrbiSkate: %s: displaced prologue differs, nothing hooked", name);
        return;
    }
    Detour_Construct(det, DetourMode_x64);
    void *stub = Detour_DetourFunction(det, (uint64_t)at, hook);
    if (!stub) {
        rs_log("OrbiSkate: %s: Detour_DetourFunction failed", name);
        return;
    }
    if (det->StubSize != displaced_len + 14) {
        rs_log("OrbiSkate: %s: Detour displaced %zu bytes but the prologue given is %zu (it must hold whole instructions: %s),"
               " restoring",
               name, det->StubSize - 14, displaced_len, "recount from the bytes at the site");
        Detour_RestoreFunction(det);
        return;
    }
    *installed = 1;
    rs_log("OrbiSkate: %s installed at 0x%lx, hook %p, stub %p, displaced %zu bytes", name, (unsigned long)at, hook, stub,
           det->StubSize - 14);
    dump_bytes("trampoline (stub)", (uintptr_t)stub, det->StubSize);
    dump_bytes("patched function start", at, 16);
}

int hook_got_import(const char *name, const char *key, const char *site_name, void *hook, void **orig) {
    const AddrSite *site = find_site(site_name);
    uint64_t stub = checked_site(site, name);
    if (!stub)
        return 0;
    // the stub is `jmp [rip+rel32]`: its GOT slot holds the library function
    uintptr_t slot = stub + 6 + (uintptr_t)(int64_t)*(const int32_t *)(stub + 2);
    if (!readable(slot, 8, NULL, NULL) || !*(const uint64_t *)slot) {
        rs_log("OrbiSkate: %s: GOT slot 0x%lx unreadable or empty", name, (unsigned long)slot);
        return 0;
    }
    *orig = (void *)*(const uint64_t *)slot;
    uint64_t target = (uint64_t)hook;
    apply_patch(name, key, slot, site->bytes, site->length, stub, (const uint8_t *)&target, 8);
    return *(const uint64_t *)slot == target;
}
