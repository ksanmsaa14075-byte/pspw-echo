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
#define RS_WATCH_FLAG RS_LOG_DIR "/watch"
#define RS_MENU_COUNTER_PERIOD_MS 10000u
#define RS_FAKE_NP_ACCOUNT_ID 0x52534b41u // "RSKA"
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

// Main module (eboot.bin): base = address of its first segment (PT_LOAD vaddr 0).
static uintptr_t g_base;
static uintptr_t g_seg_end; // end of the highest segment
static uint64_t g_t0_us;    // sceKernelGetProcessTime() at plugin_load
static volatile int g_menu_hook_installed;
static volatile unsigned long g_menu_calls;
static volatile size_t g_menu_graph_count;

static int find_main_module(void) {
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
        if (strcmp(info.name, "eboot.bin") != 0)
            continue;
        g_base = (uintptr_t)info.segmentInfo[0].address;
        for (uint32_t s = 0; s < info.segmentCount && s < 4; s++) {
            uintptr_t end = (uintptr_t)info.segmentInfo[s].address + info.segmentInfo[s].size;
            rs_log("ReSkate PS4:   segment %u: %p size 0x%x prot 0x%x", s, info.segmentInfo[s].address,
                   info.segmentInfo[s].size, info.segmentInfo[s].prot);
            if (end > g_seg_end)
                g_seg_end = end;
        }
        return 1;
    }
    return 0;
}

// True if [addr, addr+len) lies in one mapped, readable region. Never dereferences addr.
// ponytail: check-then-read race (region unmapped in between), fine for module/heap data that stays mapped.
static int readable(uintptr_t addr, size_t len, void **start, void **end) {
    void *s = NULL, *e = NULL;
    int32_t prot = 0;
    if (addr == 0 || sceKernelQueryMemoryProtection((void *)addr, &s, &e, &prot) != 0)
        return 0;
    if (!(prot & ORBIS_KERNEL_PROT_CPU_READ) || addr + len > (uintptr_t)e)
        return 0;
    if (start)
        *start = s;
    if (end)
        *end = e;
    return 1;
}

static int read_u64(uintptr_t addr, uint64_t *out) {
    if (!readable(addr, sizeof(*out), NULL, NULL))
        return 0;
    *out = *(const volatile uint64_t *)addr;
    return 1;
}

static unsigned long elapsed_ms(void) {
    return (unsigned long)((sceKernelGetProcessTime() - g_t0_us) / 1000);
}

// Called when backend_services becomes non-null: validates the pointer, reads its vtable word.
static void check_backend_services(uint64_t obj) {
    rs_log("ReSkate PS4: [+%lu ms] backend_services = 0x%lx", elapsed_ms(), (unsigned long)obj);
    void *s = NULL, *e = NULL;
    if (!readable(obj, 8, &s, &e)) {
        rs_log("ReSkate PS4: object 0x%lx is NOT in a mapped readable range, vtable not read", (unsigned long)obj);
        return;
    }
    rs_log("ReSkate PS4: object mapped in [%p, %p)", s, e);
    uint64_t vtable = 0;
    if (!read_u64(obj, &vtable)) {
        rs_log("ReSkate PS4: vtable word unreadable");
        return;
    }
    uintptr_t expected = g_base + ADDR_BACKEND_SERVICES_VTABLE;
    int in_module = vtable >= g_base && vtable < g_seg_end;
    rs_log("ReSkate PS4: vtable = 0x%lx, expected 0x%lx, in main module [0x%lx, 0x%lx): %s", (unsigned long)vtable,
           (unsigned long)expected, (unsigned long)g_base, (unsigned long)g_seg_end, in_module ? "yes" : "NO");
    if (vtable == expected)
        rs_log("ReSkate PS4: OFFSET VALIDATED (backend_services non-null, expected vtable)");
    else
        rs_log("ReSkate PS4: vtable MISMATCH: offset or vtable address is wrong");
}

#define RS_SCAN_FLAG RS_LOG_DIR "/scan_menu"
#define RS_SCAN_START_MS 90000u // the splash failure screen is expected by then
#define RS_SCAN_END_MS 270000u  // 3 minutes of scans
#define RS_SCAN_PERIOD_MS 15000u
#define RS_SCAN_MAX_HITS 16

static uintptr_t g_scan_hits[RS_SCAN_MAX_HITS];
static size_t g_scan_hit_count;

static int scan_hit_known(uintptr_t p) {
    for (size_t i = 0; i < g_scan_hit_count; i++)
        if (g_scan_hits[i] == p)
            return 1;
    return 0;
}

// Read-only search of the splash failure bytecode header in the process memory. Walks the virtual memory map and only
// reads regions that are CPU read+write (heap-like data, protection 3) and not part of the main module.
// Logs each new hit with the page protection and 64 bytes around it. Returns the number of hits seen so far.
// ponytail: protection/start/end come from OrbisKernelVirtualQueryInfo fields named unk01/unk02/unk04 in this SDK.
static size_t scan_for_menu_header(void) {
    uintptr_t addr = 0;
    size_t regions = 0, scanned_mb = 0;
    for (;;) {
        OrbisKernelVirtualQueryInfo info;
        memset(&info, 0, sizeof(info));
        if (sceKernelVirtualQuery((const void *)addr, 1 /* find next */, &info, sizeof(info)) != 0)
            break;
        uintptr_t start = (uintptr_t)info.unk01, end = (uintptr_t)info.unk02;
        if (end <= start || end <= addr)
            break;
        addr = end;
        int in_module = start >= g_base && start < g_seg_end;
        if (info.unk04 != 3 || in_module)
            continue;
        regions++;
        for (uintptr_t p = start; p + sizeof(ADDR_MENU_SESSION_FAILURE_HEADER) <= end; p++) {
            if (*(const volatile uint8_t *)p != ADDR_MENU_SESSION_FAILURE_HEADER[0])
                continue;
            if (memcmp((const void *)p, ADDR_MENU_SESSION_FAILURE_HEADER, sizeof(ADDR_MENU_SESSION_FAILURE_HEADER)) != 0 ||
                scan_hit_known(p) || g_scan_hit_count >= RS_SCAN_MAX_HITS)
                continue;
            g_scan_hits[g_scan_hit_count++] = p;
            // 16 bytes before the header, clamped to the region, up to 64 bytes in total.
            uintptr_t from = p - start >= 16 ? p - 16 : start;
            size_t n = end - from < 64 ? end - from : 64;
            char hex[64 * 3 + 1];
            for (size_t k = 0; k < n; k++)
                snprintf(&hex[k * 3], 4, "%02x ", ((const volatile uint8_t *)from)[k]);
            rs_log("ReSkate PS4: [+%lu ms] menu failure header FOUND at 0x%lx, region 0x%lx-0x%lx prot %d type %d", elapsed_ms(),
                   (unsigned long)p, (unsigned long)start, (unsigned long)end, info.unk04, info.unk05);
            rs_log("ReSkate PS4:   64 bytes from 0x%lx: %s", (unsigned long)from, hex);
        }
        scanned_mb += (end - start) >> 20;
        sceKernelUsleep(1000); // do not starve the game
    }
    rs_log("ReSkate PS4: [+%lu ms] menu scan done: %zu hit(s) so far, %zu regions, %zu MiB scanned", elapsed_ms(),
           g_scan_hit_count, regions, scanned_mb);
    return g_scan_hit_count;
}

// Hex dump of up to n bytes at addr into the log (guarded read).
static void dump_bytes(const char *label, uintptr_t addr, size_t n) {
    void *end = NULL;
    if (!readable(addr, 8, NULL, &end)) {
        rs_log("ReSkate PS4:   %s 0x%lx: not readable", label, (unsigned long)addr);
        return;
    }
    if (addr + n > (uintptr_t)end)
        n = (uintptr_t)end - addr;
    char hex[128 * 3 + 1];
    if (n > 128)
        n = 128;
    for (size_t k = 0; k < n; k++)
        snprintf(&hex[k * 3], 4, "%02x ", ((const volatile uint8_t *)addr)[k]);
    uint64_t first = *(const volatile uint64_t *)addr;
    rs_log("ReSkate PS4:   %s 0x%lx (first word 0x%lx%s): %s", label, (unsigned long)addr, (unsigned long)first,
           (first >= g_base && first < g_seg_end) ? " = IN MAIN MODULE" : "", hex);
}

static size_t g_ptr_phase_hits; // number of header hits already followed by a pointer search

// Read-only: search 8-byte aligned values equal to one of the targets (block starts, headers, the repeated pointers found before
// each header) in every CPU RW region, skipping the matched blocks themselves; log object candidates.
static void scan_for_pointers(void) {
    uintptr_t targets[RS_SCAN_MAX_HITS * 4];
    size_t nt = 0;
    for (size_t i = 0; i < g_scan_hit_count && nt + 4 <= sizeof(targets) / sizeof(targets[0]); i++) {
        uintptr_t h = g_scan_hits[i], block = h - 0x10;
        uint64_t rep = 0;
        targets[nt++] = block;
        targets[nt++] = h;
        if (read_u64(block, &rep) && rep) {
            targets[nt++] = rep;
            rs_log("ReSkate PS4: repeated pointer before header #%zu = 0x%lx", i, (unsigned long)rep);
            dump_bytes("repeated pointer target", rep, 64);
        }
    }
    uintptr_t addr = 0;
    size_t found = 0;
    for (;;) {
        OrbisKernelVirtualQueryInfo info;
        memset(&info, 0, sizeof(info));
        if (sceKernelVirtualQuery((const void *)addr, 1, &info, sizeof(info)) != 0)
            break;
        uintptr_t start = (uintptr_t)info.unk01, end = (uintptr_t)info.unk02;
        if (end <= start || end <= addr)
            break;
        addr = end;
        if (info.unk04 != 3)
            continue;
        for (uintptr_t q = (start + 7) & ~(uintptr_t)7; q + 8 <= end; q += 8) {
            uint64_t v = *(const volatile uint64_t *)q;
            if (v < 0x10000)
                continue;
            size_t t = 0;
            while (t < nt && targets[t] != v)
                t++;
            if (t == nt)
                continue;
            int self = 0; // inside one of the blocks (the repeated pointers live there)
            for (size_t i = 0; i < g_scan_hit_count; i++)
                if (q >= g_scan_hits[i] - 0x10 && q < g_scan_hits[i] + 0x40)
                    self = 1;
            if (self || found >= 32)
                continue;
            found++;
            rs_log("ReSkate PS4: [+%lu ms] pointer to 0x%lx found at 0x%lx (region 0x%lx-0x%lx)%s", elapsed_ms(),
                   (unsigned long)v, (unsigned long)q, (unsigned long)start, (unsigned long)end,
                   (q >= g_base && q < g_seg_end) ? " IN MAIN MODULE DATA" : "");
            // PC layout: graph + 0x38 = bytecode, graph + 0 = vtable. Show both readings.
            dump_bytes("object if ptr at +0x38 :", q - 0x38, 64);
            dump_bytes("64 bytes from the pointer", q, 64);
        }
        sceKernelUsleep(1000);
    }
    rs_log("ReSkate PS4: [+%lu ms] pointer search done: %zu candidate(s), %zu target(s)", elapsed_ms(), found, nt);
}

#define RS_WATCH_START_DELAY_US (60u * 1000u * 1000u) // stay silent while the game initializes
#define RS_WATCH_STACK_SIZE (64u * 1024u)
#define RS_WATCH_PERIOD_US 500000u
#define RS_WATCH_MAX_MS (10u * 60u * 1000u)
#define RS_WATCH_HEARTBEAT_MS 30000u

// Read-only watcher: polls backend_services until it becomes non-null (or 10 min).
static void *watch_thread(void *arg) {
    unsigned long last_beat = 0, last_scan = 0, last_calls = 0;
    int validated = 0;
    int32_t scan_flag = sceKernelOpen(RS_SCAN_FLAG, 0, 0);
    int scan_enabled = scan_flag >= 0;
    if (scan_enabled)
        sceKernelClose(scan_flag);
    uint64_t last_id = 0;
    sceKernelUsleep(RS_WATCH_START_DELAY_US); // first build started at once and froze the game (black screen)
    rs_log("ReSkate PS4: [+%lu ms] watcher started", elapsed_ms());
    while (elapsed_ms() < RS_WATCH_MAX_MS) {
        uint64_t v = 0;
        if (!read_u64(g_base + ADDR_ENGINE_BACKEND_SERVICES, &v)) {
            rs_log("ReSkate PS4: backend_services slot unreadable, watcher stops");
            return NULL;
        }
        if (v != 0 && !validated) {
            validated = 1;
            check_backend_services(v);
        }
        uint64_t id = 0;
        if (read_u64(g_base + ADDR_PLATFORM_ID_CACHE, &id) && id != last_id) {
            uint64_t null_id = 0;
            read_u64(g_base + ADDR_PLATFORM_ID_NULL, &null_id);
            rs_log("ReSkate PS4: [+%lu ms] platform id cache = 0x%lx (null sentinel 0x%lx, fake 0x%x)", elapsed_ms(),
                   (unsigned long)id, (unsigned long)null_id, RS_FAKE_NP_ACCOUNT_ID);
            last_id = id;
        }
        if (scan_enabled && elapsed_ms() >= RS_SCAN_START_MS && elapsed_ms() <= RS_SCAN_END_MS &&
            elapsed_ms() - last_scan >= RS_SCAN_PERIOD_MS) {
            last_scan = elapsed_ms();
            scan_for_menu_header();
            if (g_scan_hit_count > g_ptr_phase_hits) {
                g_ptr_phase_hits = g_scan_hit_count;
                scan_for_pointers();
            }
        }
        if (g_menu_hook_installed && elapsed_ms() - last_calls >= RS_MENU_COUNTER_PERIOD_MS) {
            last_calls = elapsed_ms();
            rs_log("ReSkate PS4: [+%lu ms] menu_expression calls so far: %lu, distinct graphs: %zu", last_calls,
                   (unsigned long)g_menu_calls, (size_t)g_menu_graph_count);
        }
        if (v != 0) {
            sceKernelUsleep(RS_WATCH_PERIOD_US);
            continue;
        }
        if (elapsed_ms() - last_beat >= RS_WATCH_HEARTBEAT_MS) {
            last_beat = elapsed_ms();
            rs_log("ReSkate PS4: [+%lu ms] backend_services still 0", last_beat);
        }
        sceKernelUsleep(RS_WATCH_PERIOD_US);
    }
    rs_log("ReSkate PS4: watcher timeout, backend_services never became non-null");
    return NULL;
}

// Read-only check of every patch site: logs match/mismatch, writes nothing.
static void verify_sites(void) {
    size_t ok = 0, total = sizeof(ADDR_SITES) / sizeof(ADDR_SITES[0]);
    for (size_t i = 0; i < total; i++) {
        const AddrSite *site = &ADDR_SITES[i];
        uintptr_t addr = g_base + site->offset;
        if (!readable(addr, site->length, NULL, NULL)) {
            rs_log("ReSkate PS4: site %s at 0x%lx: NOT READABLE", site->name, (unsigned long)addr);
        } else if (memcmp((const void *)addr, site->bytes, site->length) != 0) {
            const uint8_t *b = (const uint8_t *)addr;
            rs_log("ReSkate PS4: site %s at 0x%lx: MISMATCH (got %02x %02x %02x %02x %02x %02x ...)", site->name,
                   (unsigned long)addr, b[0], b[1], b[2], b[3], b[4], b[5]);
        } else {
            rs_log("ReSkate PS4: site %s at 0x%lx: bytes OK (%u)", site->name, (unsigned long)addr, site->length);
            ok++;
        }
    }
    rs_log("ReSkate PS4: %zu/%zu patch sites verified (dry run, nothing patched)", ok, total);
}

#define RS_PAGE_SIZE 0x4000u // PS4 page size; every patch below lies inside one page

// Opt-in code patch: needs the flag file, verifies `expected` in memory, writes `patch` at `target` (RWX during the write,
// original protection restored), reads it back. Any mismatch: nothing is written.
static void apply_patch(const char *name, const char *flag_path, uintptr_t target, const uint8_t *expected,
                        size_t expected_len, uintptr_t expected_at, const uint8_t *patch, size_t patch_len) {
    int32_t flag = sceKernelOpen(flag_path, 0, 0);
    if (flag < 0) {
        rs_log("ReSkate PS4: %s disabled (no %s)", name, flag_path);
        return;
    }
    sceKernelClose(flag);

    void *region_start = NULL, *region_end = NULL;
    int32_t orig_prot = 0;
    if (sceKernelQueryMemoryProtection((void *)target, &region_start, &region_end, &orig_prot) != 0 ||
        !readable(expected_at, expected_len, NULL, NULL)) {
        rs_log("ReSkate PS4: %s: 0x%lx not readable, nothing patched", name, (unsigned long)target);
        return;
    }
    if (memcmp((const void *)expected_at, expected, expected_len) != 0) {
        const uint8_t *b = (const uint8_t *)expected_at;
        rs_log("ReSkate PS4: %s: bytes at 0x%lx MISMATCH (got %02x %02x %02x %02x %02x %02x ...), nothing patched", name,
               (unsigned long)expected_at, b[0], b[1], b[2], b[3], b[4], b[5]);
        return;
    }
    uintptr_t page = target & ~(uintptr_t)(RS_PAGE_SIZE - 1);
    rs_log("ReSkate PS4: %s: target 0x%lx, page 0x%lx, original protection 0x%x", name, (unsigned long)target,
           (unsigned long)page, orig_prot);
    int32_t r1 = sceKernelMprotect((void *)page, RS_PAGE_SIZE, VM_PROT_ALL);
    if (r1 != 0) {
        rs_log("ReSkate PS4: %s: mprotect(RWX) failed 0x%x, nothing patched", name, r1);
        return;
    }
    memcpy((void *)target, patch, patch_len);
    int32_t r2 = sceKernelMprotect((void *)page, RS_PAGE_SIZE, orig_prot);
    rs_log("ReSkate PS4: %s: written, mprotect restore = 0x%x, read back %s", name, r2,
           memcmp((const void *)target, patch, patch_len) == 0 ? "matches" : "DIFFERS");
}

// Experimental (option C): make sceNpGetAccountIdA(userId, &id) succeed with a fake id. Overwrites the first 10 bytes of the
// import stub with `mov qword [rsi], imm32 ; xor eax, eax ; ret`.
static void patch_np_account_id(void) {
    uint8_t patch[10] = {0x48, 0xc7, 0x06, 0, 0, 0, 0, 0x31, 0xc0, 0xc3};
    uint32_t id = RS_FAKE_NP_ACCOUNT_ID;
    memcpy(&patch[3], &id, sizeof(id)); // imm32, sign-extended to 64 bits (id < 0x80000000)
    uintptr_t stub = g_base + ADDR_NP_GET_ACCOUNT_ID_A_STUB;
    apply_patch("patch_np", RS_LOG_DIR "/patch_np", stub, ADDR_NP_GET_ACCOUNT_ID_A_STUB_BYTES,
                sizeof(ADDR_NP_GET_ACCOUNT_ID_A_STUB_BYTES), stub, patch, sizeof(patch));
}

// Experimental (option B): `je` -> `jmp` after the allocation of the login manager in rs_backend_services_ctor, as if the
// allocation had failed (no constructor, null service registered).
static void patch_login_manager(void) {
    uintptr_t ctx = g_base + ADDR_LOGIN_ALLOC_CONTEXT;
    const uint8_t patch[1] = {0xeb};
    apply_patch("patch_login", RS_LOG_DIR "/patch_login", ctx + ADDR_LOGIN_ALLOC_JE_INDEX,
                ADDR_LOGIN_ALLOC_CONTEXT_BYTES, sizeof(ADDR_LOGIN_ALLOC_CONTEXT_BYTES), ctx, patch, sizeof(patch));
}

static const AddrSite *find_site(const char *name) {
    for (size_t i = 0; i < sizeof(ADDR_SITES) / sizeof(ADDR_SITES[0]); i++)
        if (strcmp(ADDR_SITES[i].name, name) == 0)
            return &ADDR_SITES[i];
    return NULL;
}

// Experimental: force the Flow callable getIsOnlineEnabled to false. The four adapters store the constant `true`:
//   adapters A/B   (+0x68): c6 07 01 c3            mov byte [rdi],1 ; ret      -> imm8 at offset 2
//   adapters args  (+0x50): 48 8b 06 c6 00 01 c3   mov rax,[rsi]; mov byte [rax],1 ; ret -> imm8 at offset 5
// Each is patched only if its 32 bytes (ADDR_SITES) match. notes/re/global_offline_online_enabled.md section 2.
static void patch_flow(void) {
    static const struct {
        const char *site;
        unsigned imm_offset;
    } targets[] = {
        // The 32-byte windows of the args adapters overlap the +0x68 adapters 16 bytes further: patch the args first.
        {"flow_adapter_args_a", 5},
        {"flow_adapter_args_b", 5},
        {"flow_adapter_a", 2},
        {"flow_adapter_b", 2},
    };
    int32_t flag = sceKernelOpen(RS_LOG_DIR "/patch_flow", 0, 0);
    if (flag < 0) {
        rs_log("ReSkate PS4: patch_flow disabled (no %s)", RS_LOG_DIR "/patch_flow");
        return;
    }
    sceKernelClose(flag);
    const uint8_t zero[1] = {0x00};
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++) {
        const AddrSite *site = find_site(targets[i].site);
        if (!site)
            continue;
        uintptr_t at = g_base + site->offset;
        apply_patch(targets[i].site, RS_LOG_DIR "/patch_flow", at + targets[i].imm_offset, site->bytes, site->length, at,
                    zero, sizeof(zero));
    }
}

#define RS_HOOK_MENU_FLAG RS_LOG_DIR "/hook_menu"
#define RS_MENU_MAX_GRAPHS 200

typedef void (*menu_expression_fn)(void *, uint64_t, uint64_t, uint64_t, uint64_t, void *);

static Detour g_menu_detour;
static volatile int g_menu_lock;
static uintptr_t g_menu_graphs[RS_MENU_MAX_GRAPHS];

static int header_at(uintptr_t addr) {
    return readable(addr, sizeof(ADDR_MENU_SESSION_FAILURE_HEADER), NULL, NULL) &&
           memcmp((const void *)addr, ADDR_MENU_SESSION_FAILURE_HEADER, sizeof(ADDR_MENU_SESSION_FAILURE_HEADER)) == 0;
}

// Does the value p point to the failure bytecode? Tries: p is the block (header at +0x10), p is the header, or p is a blob
// object holding the block at +0x18 / +0x28 (layout seen on the console).
static const char *points_to_header(uint64_t p) {
    uint64_t b = 0;
    if (!p)
        return NULL;
    if (header_at(p + 0x10))
        return "block (header at +0x10)";
    if (header_at(p))
        return "header itself";
    if (read_u64(p + 0x18, &b) && b && header_at(b + 0x10))
        return "blob (+0x18 -> block)";
    if (read_u64(p + 0x28, &b) && b && header_at(b + 0x10))
        return "blob (+0x28 -> block)";
    return NULL;
}

// Hook of rs_menu_expression (Ghidra 0x064e6e60): logs each new graph (this[1]) once, then calls the original unchanged.
static void menu_expression_hook(void *self, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, void *observer) {
    __sync_fetch_and_add(&g_menu_calls, 1);
    uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    uint64_t graph = 0;
    int is_new = 0;
    if (read_u64((uintptr_t)self + 8, &graph) && graph) {
        while (__sync_lock_test_and_set(&g_menu_lock, 1))
            ;
        size_t n = g_menu_graph_count, i = 0;
        while (i < n && g_menu_graphs[i] != graph)
            i++;
        if (i == n && n < RS_MENU_MAX_GRAPHS) {
            g_menu_graphs[n] = graph;
            g_menu_graph_count = n + 1;
            is_new = 1;
        }
        __sync_lock_release(&g_menu_lock);
    }
    if (is_new) {
        rs_log("ReSkate PS4: [+%lu ms] menu_expression NEW graph #%zu: this=%p graph=0x%lx ret=0x%lx (Ghidra 0x%lx) a2=0x%lx "
               "a3=0x%lx a4=0x%lx a5=0x%lx observer=%p",
               elapsed_ms(), (size_t)g_menu_graph_count, self, (unsigned long)graph, (unsigned long)ret,
               (unsigned long)(ret - g_base + 0x1000000), (unsigned long)a2, (unsigned long)a3, (unsigned long)a4,
               (unsigned long)a5, observer);
        dump_bytes("graph", graph, 128);
        static const unsigned offs[4] = {0x38, 0x58, 0x60, 0x68};
        for (int k = 0; k < 4; k++) {
            uint64_t p = 0;
            if (!read_u64(graph + offs[k], &p)) {
                rs_log("ReSkate PS4:   graph+0x%x: unreadable", offs[k]);
                continue;
            }
            const char *m = points_to_header(p);
            rs_log("ReSkate PS4:   graph+0x%x = 0x%lx%s%s", offs[k], (unsigned long)p, m ? "  <== FAILURE HEADER via " : "",
                   m ? m : "");
        }
    }
    menu_expression_fn orig = (menu_expression_fn)g_menu_detour.StubPtr;
    orig(self, a2, a3, a4, a5, observer);
}

// Opt-in logging hook on rs_menu_expression with the SDK Detour (14-byte absolute jump). The SDK copies the displaced
// instructions without relocating them, so the displaced bytes must be free of RIP-relative operands: here
// `push rbp; mov rbp,rsp; push r15; push r14; push r12; push rbx; cmp byte [rdi+0x28],0` = 15 bytes, no RIP use.
static void hook_menu_expression(void) {
    int32_t flag = sceKernelOpen(RS_HOOK_MENU_FLAG, 0, 0);
    if (flag < 0) {
        rs_log("ReSkate PS4: hook_menu disabled (no %s)", RS_HOOK_MENU_FLAG);
        return;
    }
    sceKernelClose(flag);
    const AddrSite *site = find_site("menu_expression");
    if (!site)
        return;
    uintptr_t at = g_base + site->offset;
    if (!readable(at, site->length, NULL, NULL) || memcmp((const void *)at, site->bytes, site->length) != 0) {
        rs_log("ReSkate PS4: hook_menu: bytes at 0x%lx MISMATCH, nothing hooked", (unsigned long)at);
        return;
    }
    static const uint8_t displaced[15] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56,
                                          0x41, 0x54, 0x53, 0x80, 0x7f, 0x28, 0x00};
    if (memcmp((const void *)at, displaced, sizeof(displaced)) != 0) {
        rs_log("ReSkate PS4: hook_menu: displaced prologue differs, nothing hooked");
        return;
    }
    Detour_Construct(&g_menu_detour, DetourMode_x64);
    void *stub = Detour_DetourFunction(&g_menu_detour, (uint64_t)at, (void *)menu_expression_hook);
    if (!stub) {
        rs_log("ReSkate PS4: hook_menu: Detour_DetourFunction failed");
        return;
    }
    if (g_menu_detour.StubSize != sizeof(displaced) + 14) {
        rs_log("ReSkate PS4: hook_menu: unexpected displaced size %zu (want %zu), restoring", g_menu_detour.StubSize - 14,
               sizeof(displaced));
        Detour_RestoreFunction(&g_menu_detour);
        return;
    }
    g_menu_hook_installed = 1;
    rs_log("ReSkate PS4: hook_menu installed at 0x%lx, hook %p, stub %p, displaced %zu bytes", (unsigned long)at,
           (void *)menu_expression_hook, stub, g_menu_detour.StubSize - 14);
    dump_bytes("trampoline (stub)", (uintptr_t)stub, g_menu_detour.StubSize);
    dump_bytes("patched function start", at, 16);
}

int32_t attr_public plugin_load(int32_t argc, const char *argv[]) {
    g_t0_us = sceKernelGetProcessTime();
    rs_log("ReSkate PS4 loaded (plugin_load called)");

    // Read-only on the game: no hook, no memory write.
    if (!find_main_module()) {
        rs_log("ReSkate PS4: main module not found");
        return 0;
    }
    rs_log("ReSkate PS4: main module base = 0x%lx, end = 0x%lx", (unsigned long)g_base, (unsigned long)g_seg_end);

    uintptr_t sig = g_base + ADDR_SIGNATURE_OFFSET;
    if (!readable(sig, sizeof(ADDR_SIGNATURE), NULL, NULL)) {
        rs_log("ReSkate PS4: signature address 0x%lx not readable", (unsigned long)sig);
        return 0;
    }
    if (memcmp((const void *)sig, ADDR_SIGNATURE, sizeof(ADDR_SIGNATURE)) != 0) {
        const uint8_t *b = (const uint8_t *)sig;
        rs_log("ReSkate PS4: build non supportée (signature at 0x%lx: %02x %02x %02x %02x ...)", (unsigned long)sig,
               b[0], b[1], b[2], b[3]);
        return 0;
    }
    rs_log("ReSkate PS4: build 1.25 détectée (signature OK)");
    verify_sites();
    patch_np_account_id();
    patch_login_manager();
    patch_flow();
    hook_menu_expression();

    uint64_t backend_services = 0;
    if (!read_u64(g_base + ADDR_ENGINE_BACKEND_SERVICES, &backend_services)) {
        rs_log("ReSkate PS4: backend_services slot unreadable");
        return 0;
    }
    rs_log("ReSkate PS4: backend_services = 0x%lx", (unsigned long)backend_services);

    // Reached only if the module was found, the signature matched and the read worked.
    rs_notify("ReSkate Loaded");
    rs_log("ReSkate PS4: ReSkate Loaded (notification sent)");

    // The watcher thread is opt-in: the first build with it left the game on a black screen at 0 fps.
    // Enable it by creating the file RS_WATCH_FLAG on the console.
    int32_t flag = sceKernelOpen(RS_WATCH_FLAG, 0, 0);
    if (flag < 0) {
        rs_log("ReSkate PS4: watcher disabled (no %s)", RS_WATCH_FLAG);
        return 0;
    }
    sceKernelClose(flag);
    OrbisPthread th;
    OrbisPthreadAttr attr;
    scePthreadAttrInit(&attr);
    scePthreadAttrSetstacksize(&attr, RS_WATCH_STACK_SIZE);
    if (scePthreadCreate(&th, &attr, watch_thread, NULL, "rs_watch") == 0)
        scePthreadDetach(th);
    else
        rs_log("ReSkate PS4: scePthreadCreate failed, no watcher");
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
