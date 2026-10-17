// SPDX-License-Identifier: GPL-3.0-or-later
//
// OrbiSkate - GoldHEN plugin porting ReSkate (https://github.com/Dingo-Shenanigans/ReSkate) to skate. on PS4.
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

#include "features/profile/save_db.h"
#include "plugin/log.h"

#if defined(PS4_VERSION_125)
#include "build/ps4-1.25/addr.h"
#elif defined(PS4_VERSION_130)
#include "build/ps4-1.30/addr.h"
#else
#include "build/ps4-1.29/addr.h"
#endif

#define attr_public __attribute__((visibility("default")))
#define attr_module_hidden __attribute__((weak)) __attribute__((visibility("hidden")))

// Metadata read by the GoldHEN plugin loader.
attr_public const char *g_pluginName = "orbiskate";
attr_public const char *g_pluginDesc = "OrbiSkate";
attr_public const char *g_pluginAuth = "OrbiSkate contributors";
attr_public uint32_t g_pluginVersion = 0x00000001;

#define RS_LOG_DIR "/data/OrbiSkate"
#define RS_LOG_FILE RS_LOG_DIR "/orbiskate.log"
#define RS_CONFIG_FILE RS_LOG_DIR "/config.ini"
#if defined(PS4_VERSION_130)
#define RS_LOCAL_CHALLENGES 0
#else
#define RS_LOCAL_CHALLENGES 1
#endif
#define RS_MENU_COUNTER_PERIOD_MS 10000u
#define RS_FAKE_NP_ACCOUNT_ID 0x52534b41u // "RSKA"
// FreeBSD open flags.
#define RS_O_WRONLY 0x0001
#define RS_O_APPEND 0x0008
#define RS_O_CREAT 0x0200

// Log to klog and append to RS_LOG_FILE (klog loses lines; the file does not).
void rs_log(const char *fmt, ...) {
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

// Feature switches, on by default as below. RS_CONFIG_FILE is optional and only overrides: one `key=1` (on) or
// `key=0` (off) per line, `#` starts a comment.
static struct {
    const char *key;
    int on;
} RS_CONFIG[] = {
    // local_challenges: 1.29 only; the 1.30 catalog layout is not reversed and loading challenges.json is the 1.30 crash suspect.
    {"patch_np", 0},           {"patch_login", 0},          {"patch_flow", 1},
    {"scan_menu", 0},       {"hook_menu", 0},          {"hook_exec", 0},            {"client_tick", 1},
    {"level_request", 0},   {"hook_level_request", 1}, {"request_baseline", 0},     {"enable_chunks", 1},
    {"local_entitlements", 1}, {"local_play_events", 1}, {"starter_loadout", 1},    {"expr_trace", 0},
    {"log_event_send", 1},  {"log_challenges", 1},  {"patch_readiness", 1},    {"notify_entitlements", 1},  {"session_fail_bam", 1},
    {"async_prepare", 1},   {"log_async_prepare", 0},  {"replay_onboarding", 1},    {"unlock_neighborhoods", 1},
    {"unlock_slots", 0},    {"save_db", 1},          {"local_challenges", RS_LOCAL_CHALLENGES},
    {"local_user_values", 1}, {"local_loadouts", 1}, {"local_quests", 1}, {"local_triggers", 1}, {"local_news", 1},
};
#define RS_CONFIG_COUNT (sizeof(RS_CONFIG) / sizeof(RS_CONFIG[0]))
// lm_level= in config.ini: bam (default, BAM_LevelRoot), none (Root alone) or any asset path of the level registry.
static char g_lm_level[160] = "bam";

static int cfg_enabled(const char *key) {
    for (size_t i = 0; i < RS_CONFIG_COUNT; i++)
        if (strcmp(RS_CONFIG[i].key, key) == 0)
            return RS_CONFIG[i].on;
    return 0;
}

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t')
        s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r'))
        *--e = 0;
    return s;
}

static void load_config(void) {
    static char buf[4096];
    int32_t fd = sceKernelOpen(RS_CONFIG_FILE, 0, 0);
    int64_t n = 0;
    if (fd < 0) {
        rs_log("OrbiSkate: no %s, built-in defaults", RS_CONFIG_FILE);
    } else {
        n = (int64_t)sceKernelRead(fd, buf, sizeof(buf) - 1); // the SDK declares size_t, errors are negative
        sceKernelClose(fd);
    }
    buf[n > 0 ? n : 0] = 0;
    for (char *line = buf, *next; line; line = next) {
        next = strchr(line, '\n');
        if (next)
            *next++ = 0;
        char *hash = strchr(line, '#');
        if (hash)
            *hash = 0;
        char *eq = strchr(line, '=');
        if (!eq) {
            if (*trim(line))
                rs_log("OrbiSkate: config: ignored line '%s'", trim(line));
            continue;
        }
        *eq = 0;
        char *key = trim(line), *value = trim(eq + 1);
        if (strcmp(key, "lm_level") == 0) {
            if (*value && strlen(value) < sizeof(g_lm_level))
                strcpy(g_lm_level, value);
            else
                rs_log("OrbiSkate: config: lm_level='%s' empty or too long, bam", value);
            continue;
        }
        size_t i = 0;
        while (i < RS_CONFIG_COUNT && strcmp(RS_CONFIG[i].key, key) != 0)
            i++;
        if (i == RS_CONFIG_COUNT)
            rs_log("OrbiSkate: config: unknown key '%s'", key);
        else if (strcmp(value, "1") != 0 && strcmp(value, "0") != 0)
            rs_log("OrbiSkate: config: %s='%s' is not 0 or 1, default kept", key, value);
        else
            RS_CONFIG[i].on = value[0] == '1';
    }
    char line[512];
    size_t len = 0;
    for (size_t i = 0; i < RS_CONFIG_COUNT && len < sizeof(line); i++)
        len += (size_t)snprintf(line + len, sizeof(line) - len, " %s=%d", RS_CONFIG[i].key, RS_CONFIG[i].on);
    rs_log("OrbiSkate: config:%s lm_level=%s", line, g_lm_level);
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
static volatile int g_menu_hook_installed, g_exec_hook_installed;
static volatile unsigned long g_menu_calls, g_exec_calls;
static volatile size_t g_menu_graph_count;
static volatile uint64_t g_client; // set by the client_tick hook (game thread), read by the watcher

static int find_main_module(void) {
    OrbisKernelModule handles[256];
    size_t count = 0;
    if (sceKernelGetModuleList(handles, sizeof(handles) / sizeof(handles[0]), &count) != 0) {
        rs_log("OrbiSkate: sceKernelGetModuleList failed");
        return 0;
    }
    for (size_t i = 0; i < count; i++) {
        OrbisKernelModuleInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo(handles[i], &info) != 0)
            continue;
        rs_log("OrbiSkate: module %zu '%s' seg0=%p", i, info.name, info.segmentInfo[0].address);
        if (strcmp(info.name, "eboot.bin") != 0)
            continue;
        g_base = (uintptr_t)info.segmentInfo[0].address;
        for (uint32_t s = 0; s < info.segmentCount && s < 4; s++) {
            uintptr_t end = (uintptr_t)info.segmentInfo[s].address + info.segmentInfo[s].size;
            rs_log("OrbiSkate:   segment %u: %p size 0x%x prot 0x%x", s, info.segmentInfo[s].address,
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
    rs_log("OrbiSkate: [+%lu ms] backend_services = 0x%lx", elapsed_ms(), (unsigned long)obj);
    void *s = NULL, *e = NULL;
    if (!readable(obj, 8, &s, &e)) {
        rs_log("OrbiSkate: object 0x%lx is NOT in a mapped readable range, vtable not read", (unsigned long)obj);
        return;
    }
    rs_log("OrbiSkate: object mapped in [%p, %p)", s, e);
    uint64_t vtable = 0;
    if (!read_u64(obj, &vtable)) {
        rs_log("OrbiSkate: vtable word unreadable");
        return;
    }
    uintptr_t expected = g_base + ADDR_BACKEND_SERVICES_VTABLE;
    int in_module = vtable >= g_base && vtable < g_seg_end;
    rs_log("OrbiSkate: vtable = 0x%lx, expected 0x%lx, in main module [0x%lx, 0x%lx): %s", (unsigned long)vtable,
           (unsigned long)expected, (unsigned long)g_base, (unsigned long)g_seg_end, in_module ? "yes" : "NO");
    if (vtable == expected)
        rs_log("OrbiSkate: OFFSET VALIDATED (backend_services non-null, expected vtable)");
    else
        rs_log("OrbiSkate: vtable MISMATCH: offset or vtable address is wrong");
}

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
            rs_log("OrbiSkate: [+%lu ms] menu failure header FOUND at 0x%lx, region 0x%lx-0x%lx prot %d type %d", elapsed_ms(),
                   (unsigned long)p, (unsigned long)start, (unsigned long)end, info.unk04, info.unk05);
            rs_log("OrbiSkate:   64 bytes from 0x%lx: %s", (unsigned long)from, hex);
        }
        scanned_mb += (end - start) >> 20;
        sceKernelUsleep(1000); // do not starve the game
    }
    rs_log("OrbiSkate: [+%lu ms] menu scan done: %zu hit(s) so far, %zu regions, %zu MiB scanned", elapsed_ms(),
           g_scan_hit_count, regions, scanned_mb);
    return g_scan_hit_count;
}

// Hex dump of up to n bytes at addr into the log (guarded read).
static void dump_bytes(const char *label, uintptr_t addr, size_t n) {
    void *end = NULL;
    if (!readable(addr, 8, NULL, &end)) {
        rs_log("OrbiSkate:   %s 0x%lx: not readable", label, (unsigned long)addr);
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
    rs_log("OrbiSkate:   %s 0x%lx (first word 0x%lx%s): %s", label, (unsigned long)addr, (unsigned long)first,
           (first >= g_base && first < g_seg_end) ? " = IN MAIN MODULE" : "", hex);
}

// Copies the C string at p (guarded) into out; "" when unreadable.
static void read_cstr(uint64_t p, char *out, size_t n) {
    void *end = NULL;
    out[0] = 0;
    if (!p || !readable(p, 1, NULL, &end))
        return;
    size_t max = (uintptr_t)end - p < n - 1 ? (uintptr_t)end - p : n - 1;
    size_t i = 0;
    for (; i < max && ((const volatile char *)p)[i]; i++)
        out[i] = ((const volatile char *)p)[i];
    out[i] = 0;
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
            rs_log("OrbiSkate: repeated pointer before header #%zu = 0x%lx", i, (unsigned long)rep);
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
            rs_log("OrbiSkate: [+%lu ms] pointer to 0x%lx found at 0x%lx (region 0x%lx-0x%lx)%s", elapsed_ms(),
                   (unsigned long)v, (unsigned long)q, (unsigned long)start, (unsigned long)end,
                   (q >= g_base && q < g_seg_end) ? " IN MAIN MODULE DATA" : "");
            // PC layout: graph + 0x38 = bytecode, graph + 0 = vtable. Show both readings.
            dump_bytes("object if ptr at +0x38 :", q - 0x38, 64);
            dump_bytes("64 bytes from the pointer", q, 64);
        }
        sceKernelUsleep(1000);
    }
    rs_log("OrbiSkate: [+%lu ms] pointer search done: %zu candidate(s), %zu target(s)", elapsed_ms(), found, nt);
}

// Read-only probe of what client state 9 "Loading level" may wait for. Logs only the values that changed.
// Watcher thread: reads memory, never calls the game.
#define RS_STALL_PERIOD_MS 5000u
static uint64_t stall_u8(uint64_t addr) {
    return readable(addr, 1, NULL, NULL) ? *(const volatile uint8_t *)addr : ~0ull;
}
static uint64_t stall_u32(uint64_t addr) {
    return readable(addr, 4, NULL, NULL) ? *(const volatile uint32_t *)addr : ~0ull;
}
static uint64_t stall_u64(uint64_t addr) {
    uint64_t v = ~0ull;
    read_u64(addr, &v);
    return v;
}

// Count of a native array (u32 at p-4, bit 31 masked), -1 if unreadable or above limit.
static int64_t native_count(uint64_t p, uint32_t elem, uint32_t limit) {
    if (!p || !readable(p - 4, 4, NULL, NULL))
        return -1;
    int64_t n = stall_u32(p - 4) & 0x7fffffffu;
    return n <= limit && (!n || readable(p, (size_t)n * elem, NULL, NULL)) ? n : -1;
}

static uint64_t ghidra(uint64_t p) { // module pointers shown as Ghidra addresses
    return p >= g_base && p < g_seg_end ? p - g_base + 0x1000000 : p;
}

// Logs the strings that the first 8 qwords of an object point to (printable, >= 4 chars): a cheap way to see a resource name.
static void log_strings_in(const char *label, uint64_t obj) {
    for (uint64_t k = 0; k < 8; k++) {
        char str[96];
        read_cstr(stall_u64(obj + 8 * k), str, sizeof(str));
        size_t n = 0;
        while (str[n] >= 0x20 && str[n] < 0x7f)
            n++;
        if (n >= 4 && str[n] == 0)
            rs_log("OrbiSkate:     %s +0x%lx -> '%s'", label, (unsigned long)(8 * k), str);
    }
}

// One-time details for the state 9 analysis: every distinct listener 1 item [+0x78] target, and the unresolved items of the
// spawn phase 3 list M+0x40 (node bytes, the object at node+0x20 and strings found around them).
static void probe_state9_details(uint64_t list_begin, uint64_t list_end, uint64_t m) {
    uint64_t fns[16], counts[16], other = 0;
    size_t nf = 0;
    for (uint64_t it = list_begin; it < list_end && it - list_begin < 8 * 4096; it += 8) {
        uint64_t fn = ghidra(stall_u64(stall_u64(stall_u64(it)) + 0x78));
        size_t k = 0;
        while (k < nf && fns[k] != fn)
            k++;
        if (k == nf && nf < 16)
            fns[nf] = fn, counts[nf++] = 0;
        if (k < nf)
            counts[k]++;
        else
            other++;
    }
    for (size_t k = 0; k < nf; k++) {
        uint64_t code = fns[k] >= 0x1000000 ? stall_u32(fns[k] - 0x1000000 + g_base) & 0xffffff : ~0ull;
        rs_log("OrbiSkate: [+%lu ms] listener 1 items: [+0x78] = Ghidra 0x%lx on %lu item(s)%s", elapsed_ms(), (unsigned long)fns[k],
               (unsigned long)counts[k], code == 0xc301b0 ? " (mov al,1 ; ret)" : "  <== NOT mov al,1 ; ret");
    }
    if (other)
        rs_log("OrbiSkate: listener 1 items: %lu item(s) with more than 16 distinct targets, not listed", (unsigned long)other);
    size_t shown = 0;
    for (uint64_t it = stall_u64(m + 0x40), n = 0; it != m + 0x40 && it != ~0ull && n < 4096; it = stall_u64(it), n++) {
        if (stall_u8(it + 0x30) != 0 || shown >= 8)
            continue;
        shown++;
        uint64_t obj = stall_u64(it + 0x20);
        rs_log("OrbiSkate: [+%lu ms] phase 3 (c) unresolved item %lu: node 0x%lx, object 0x%lx vtable Ghidra 0x%lx, id +0x14 = 0x%lx",
               elapsed_ms(), (unsigned long)n, (unsigned long)it, (unsigned long)obj, (unsigned long)ghidra(stall_u64(obj)),
               (unsigned long)(stall_u32(obj + 0x14) & 0xffff));
        dump_bytes("node", it, 0x38);
        dump_bytes("object", obj, 0x60);
        log_strings_in("node", it);
        log_strings_in("object", obj);
    }
}

static uint64_t ghost_level_id(uint64_t mgr) {
    uint64_t blk = stall_u64(mgr + 0x22d8) + stall_u32(g_base + ADDR_CONTEXT_LEVEL_ID_OFFSET);
    return stall_u8(blk + 0x50) ? stall_u32(blk + 0x4c) : ~0ull;
}

// Client ghosts still counted in [mgr+0x7c80] (bit 0x02 of ghost+0x78, set at 0x0675bf19 when a baseline entry creates
// or updates it, cleared with the decrement at 0x0675b6ad / 0x06759f36). Ghosts sit in 5 trees at mgr+0x28 + k*0x30
// (root at +0x38, node: left +0, right +8, key u16 +0x20, ghost +0x28), as read by FUN_0615a9f0.
// Lower-bound lookup in the game's trees as the eboot does it (key < wanted: go to +0, else candidate and go to +8).
// is_signed: the resource tree [mgr+0x22e8]+0x38 compares int keys (FUN_083ddea0, FUN_083dcb00); an unsigned compare
// walks the wrong way past any negative key (runs 430b and 432 logged NOT FOUND that way).
static uint64_t tree_find(uint64_t header, uint64_t key_off, uint32_t key, int is_signed) {
    uint64_t node = stall_u64(header + 0x10), cand = header;
    for (int depth = 0; node && node != ~0ull && node != header && depth < 64; depth++) {
        if (!readable(node, key_off + 4, NULL, NULL))
            return 0;
        uint32_t k = *(const volatile uint32_t *)(node + key_off);
        if (is_signed ? (int32_t)k < (int32_t)key : k < key) {
            node = *(const volatile uint64_t *)node;
        } else {
            cand = node;
            node = *(const volatile uint64_t *)(node + 8);
        }
    }
    return cand != header && stall_u32(cand + key_off) == key ? cand : 0;
}

// Conditions (1) and (2) of FUN_0615f6d0 for one ghost (addr.h, ADDR_GHOST_READY_SYSTEMS).
static void log_ghost_readiness(uint64_t mgr, uint64_t g) {
    uint64_t res = stall_u64(mgr + 0x22e8), entry = tree_find(res + 0x38, 0x20, (uint32_t)stall_u32(g + 0x90), 1);
    rs_log("OrbiSkate:     (1) entity 0x%lx in res 0x%lx: %s, type +0x44 = 0x%lx, +0x7e = 0x%lx (ready if & 1)",
           (unsigned long)stall_u32(g + 0x90), (unsigned long)res, entry ? "found" : "NOT FOUND",
           (unsigned long)(entry ? stall_u32(entry + 0x44) & 0xffff : ~0ull), (unsigned long)(entry ? stall_u8(entry + 0x7e) : ~0ull));
    if (entry)
        dump_bytes("res entry", entry, 0x80);
    uint64_t mode = stall_u32(mgr + 0x22e0), dep = tree_find(mgr + 0x2228, 0x20, (uint32_t)stall_u32(g + 0x24), 0);
    uint64_t idx = stall_u32(stall_u64(mgr + 0x22d8) + stall_u32(g_base + ADDR_CONTEXT_SYS_INDEX_OFFSET));
    uint64_t sys = idx < 2 ? stall_u64(g_base + ADDR_GHOST_READY_SYSTEMS + 8 * idx) : 0, svt = stall_u64(sys);
    rs_log("OrbiSkate:     (2) mgr +0x22e0 = 0x%lx (checked if 1), +0x24 in mgr+0x2228: %s (value 0x%lx), index 0x%lx, "
           "sys 0x%lx vtable Ghidra 0x%lx, [+0x80] Ghidra 0x%lx, [+0x88] Ghidra 0x%lx",
           (unsigned long)mode, dep ? "found" : "not found", (unsigned long)(dep ? stall_u64(dep + 0x28) : 0), (unsigned long)idx,
           (unsigned long)sys, (unsigned long)ghidra(svt), (unsigned long)ghidra(stall_u64(svt + 0x80)),
           (unsigned long)ghidra(stall_u64(svt + 0x88)));
}

static void log_pending_ghost(uint64_t g, unsigned k, unsigned *shown) {
    if (*shown >= 8 || (stall_u8(g + 0x78) & 2) == 0)
        return;
    (*shown)++;
    // Fields FUN_0615dd70 checks before creating the entity (FUN_083dcb00 -> +0x90): resource +0x24/+0x48/+0x50,
    // parent id +0x34 and resolved parent +0x38, +0x30 against the set 0x0d24b120, +0x6c/+0x74.
    rs_log("OrbiSkate: [+%lu ms] pending ghost (tree %u): 0x%lx vtable Ghidra 0x%lx, id 0x%lx, kind +0x10 = 0x%lx, refs +0x18 = 0x%lx "
           "+0x1c = 0x%lx, +0x24 = 0x%lx, +0x30 = 0x%lx, parent id +0x34 = 0x%lx, parent +0x38 = 0x%lx, +0x50 = 0x%lx, +0x6c = 0x%lx, "
           "+0x74 = 0x%lx, +0x78 = 0x%lx, entity +0x90 = 0x%lx, type +0x94 = 0x%lx, +0xa8 = 0x%lx, +0xb0 = 0x%lx",
           elapsed_ms(), k, (unsigned long)g, (unsigned long)ghidra(stall_u64(g)), (unsigned long)(stall_u32(g + 0x14) & 0xffff),
           (unsigned long)stall_u32(g + 0x10), (unsigned long)stall_u32(g + 0x18), (unsigned long)(stall_u32(g + 0x1c) & 0xffff),
           (unsigned long)stall_u32(g + 0x24), (unsigned long)stall_u32(g + 0x30), (unsigned long)(stall_u32(g + 0x34) & 0xffff),
           (unsigned long)stall_u64(g + 0x38), (unsigned long)stall_u32(g + 0x50), (unsigned long)stall_u32(g + 0x6c),
           (unsigned long)stall_u32(g + 0x74), (unsigned long)stall_u8(g + 0x78), (unsigned long)stall_u32(g + 0x90),
           (unsigned long)(stall_u32(g + 0x94) & 0xffff), (unsigned long)stall_u64(g + 0xa8), (unsigned long)stall_u64(g + 0xb0));
    dump_bytes("ghost", g, 0xc0);
    log_strings_in("ghost", g);
    log_ghost_readiness(g_base + ADDR_CLIENT_GHOST_MANAGER, g);
}

// One walk only, at most RS_GHOST_TREE_MAX nodes per tree. Every node is checked readable before use; the walk of a tree
// stops at the first inconsistency (unreadable node, node seen twice, stack full) and logs it: the game may change the
// trees while the watcher reads them.
#define RS_GHOST_TREE_MAX 4096u
// Set once the watcher runs: probe_pending_ghosts is then its own (shared seen[]).
// ponytail: no lock, a tick probe in flight when the flag flips can overlap the first watcher probe; add a lock if logs show it.
static volatile int g_watcher_started;
static void probe_pending_ghosts(uint64_t mgr) {
    static uint64_t seen[RS_GHOST_TREE_MAX]; // one caller at a time (game thread before the watcher, then the watcher)
    unsigned shown = 0, total = 0;
    for (unsigned k = 0; k < 6; k++) { // trees 0..4 (FUN_0615a9f0) and 5 (+0x118, created ghosts, FUN_0615dd70)
        uint64_t header = mgr + 0x28 + 0x30 * (uint64_t)k, stack[64], root = stall_u64(header + 0x10);
        unsigned sp = 0, n_seen = 0;
        const char *bad = NULL;
        if (root && root != header)
            stack[sp++] = root;
        while (sp && !bad) {
            uint64_t n = stack[--sp];
            if (!readable(n, 0x30, NULL, NULL)) {
                bad = "unreadable node";
                break;
            }
            for (unsigned i = 0; i < n_seen && !bad; i++) // ponytail: linear search, O(n^2) on 4096 nodes, watcher thread
                if (seen[i] == n)
                    bad = "node seen twice (cycle)";
            if (bad)
                break;
            if (n_seen >= RS_GHOST_TREE_MAX) {
                bad = "more than 4096 nodes";
                break;
            }
            seen[n_seen++] = n;
            log_pending_ghost(*(const volatile uint64_t *)(n + 0x28), k, &shown);
            for (int c = 0; c < 2; c++) {
                uint64_t child = *(const volatile uint64_t *)(n + 8 * (uint64_t)c);
                if (!child || child == header)
                    continue;
                if (sp >= 64) {
                    bad = "stack full (tree not balanced?)";
                    break;
                }
                stack[sp++] = child;
            }
        }
        total += n_seen;
        if (bad)
            rs_log("OrbiSkate: [+%lu ms] client ghost tree %u: walk stopped after %u node(s): %s at 0x%lx", elapsed_ms(), k,
                   n_seen, bad, (unsigned long)(sp < 64 ? stack[sp] : 0));
    }
    rs_log("OrbiSkate: [+%lu ms] client ghosts walked: %u, pending (+0x78 & 2): %u shown", elapsed_ms(), total, shown);
    // Deferred set +0x7d00 (count +0x7d20) filled by FUN_06759aa0 while [0x0d2fce30] has +0x80 != 0 and state 13, drained one
    // ghost at a time by FUN_06758c70 only while u16 +0x8988 == 0xffff.
    uint64_t owner = stall_u64(g_base + ADDR_GHOST_CLIENT_POINTER);
    rs_log("OrbiSkate: [+%lu ms] client ghost mgr: deferred +0x7d20 = 0x%lx, in progress +0x8988 = 0x%lx, [0x0d2fce30] = 0x%lx (%s)",
           elapsed_ms(), (unsigned long)stall_u32(mgr + 0x7d20), (unsigned long)(stall_u32(mgr + 0x8988) & 0xffff),
           (unsigned long)owner, owner == g_client ? "our client" : "NOT our client");
}

// 16-byte SSO string as the PlayGo entries and install chunks store it: flag byte at +0xf, bit 7 = heap pointer at +0.
static void read_sso(uint64_t s, char *out, size_t n) {
    uint64_t flag = stall_u8(s + 0xf);
    if (flag != ~0ull && (flag & 0x80)) {
        read_cstr(stall_u64(s), out, n);
        return;
    }
    read_cstr(s, out, n < 17 ? n : 17);
}

// Read-only: which install chunks are enabled and what PlayGo reported (notes/re/runtime_playgo_chunks.md).
static void probe_playgo(void) {
    uint64_t p = g_base + ADDR_PLAYGO_MANAGER, n = stall_u32(p + 0x504);
    rs_log("OrbiSkate: [+%lu ms] playgo: vtable Ghidra 0x%lx, opened +0x519 = 0x%lx, queried +0x504 = 0x%lx, all slow +0x518 = 0x%lx, "
           "groups +0x508 = 0x%lx +0x50c = 0x%lx, thread +0x510 = 0x%lx",
           elapsed_ms(), (unsigned long)ghidra(stall_u64(p)), (unsigned long)stall_u8(p + 0x519), (unsigned long)n,
           (unsigned long)stall_u8(p + 0x518), (unsigned long)stall_u32(p + 0x508), (unsigned long)stall_u32(p + 0x50c),
           (unsigned long)stall_u64(p + 0x510));
    for (uint64_t k = 0; k < n && k < 100; k++)
        rs_log("OrbiSkate:   playgo queried %lu: chunk id 0x%lx, locus 0x%lx, group 0x%lx", (unsigned long)k,
               (unsigned long)(stall_u32(p + 0x1e4 + 2 * k) & 0xffff), (unsigned long)stall_u8(p + 0x43c + k),
               (unsigned long)stall_u8(p + 0x4a0 + k));
    uint64_t e = stall_u64(p + 8), end = stall_u64(p + 0x10);
    for (unsigned k = 0; e < end && k < 64; e += 0xc0, k++) {
        char name[96];
        read_sso(e + 0x18, name, sizeof(name));
        rs_log("OrbiSkate:   playgo entry %u: id 0x%lx '%s' type 0x%lx, +0x3c = 0x%lx, +0x3d = 0x%lx, +0x41 = 0x%lx, group 0x%lx",
               k, (unsigned long)(stall_u32(e) & 0xffff), name, (unsigned long)stall_u32(e + 0x38), (unsigned long)stall_u8(e + 0x3c),
               (unsigned long)stall_u8(e + 0x3d), (unsigned long)stall_u8(e + 0x41), (unsigned long)stall_u8(e + 0x48));
    }
    uint64_t mgr = stall_u64(g_base + ADDR_SUPERBUNDLE_MANAGER_PTR);
    rs_log("OrbiSkate:   superbundle manager 0x%lx vtable Ghidra 0x%lx", (unsigned long)mgr, (unsigned long)ghidra(stall_u64(mgr)));
    uint64_t it = stall_u64(mgr + 0x148), it_end = stall_u64(mgr + 0x150);
    for (unsigned h = 0; it < it_end && h < 16; it += 8, h++) {
        uint64_t holder = stall_u64(stall_u64(stall_u64(it) + 0x58) + 0x28);
        uint64_t c = stall_u64(holder + 0x28), c_end = stall_u64(holder + 0x30);
        for (unsigned k = 0; c < c_end && k < 64; c += 8, k++) {
            uint64_t chunk = stall_u64(c);
            char name[96];
            read_sso(chunk + 0x100, name, sizeof(name));
            rs_log("OrbiSkate:   install chunk %u.%u: id %016lx%016lx '%s' type 0x%lx, enabled +0x168 = 0x%lx", h, k,
                   (unsigned long)__builtin_bswap64(stall_u64(chunk + 0xd8)), (unsigned long)__builtin_bswap64(stall_u64(chunk + 0xe0)),
                   name, (unsigned long)stall_u32(chunk + 0x118), (unsigned long)stall_u8(chunk + 0x168));
        }
    }
}

// Read-only: the load screen object (notes/re/runtime_load_screen.md). Found once by scanning RW memory for its primary
// vtable, then its first 0xb8 bytes and last info entry are logged whenever they change. Watcher thread only.
// First object outside the module whose first word is vt (and whose second is vt2, when non-zero). Full RW scan.
static uint64_t find_object(uint64_t vt, uint64_t vt2) {
    for (uintptr_t addr = 0;;) {
        OrbisKernelVirtualQueryInfo info;
        memset(&info, 0, sizeof(info));
        if (sceKernelVirtualQuery((const void *)addr, 1, &info, sizeof(info)) != 0)
            return 0;
        uintptr_t start = (uintptr_t)info.unk01, end = (uintptr_t)info.unk02;
        if (end <= start || end <= addr)
            return 0;
        addr = end;
        if (info.unk04 != 3 || (start >= g_base && start < g_seg_end))
            continue;
        for (uintptr_t q = (start + 7) & ~(uintptr_t)7; q + 0xb8 <= end; q += 8)
            if (*(const volatile uint64_t *)q == vt && (!vt2 || *(const volatile uint64_t *)(q + 8) == vt2))
                return q;
    }
}

// Login manager state (notes/re/runtime_login_flow.md): object found by its vtable, state u32 +0x68, names from the game's
// own table (10 entries). Logs every change. Watcher thread, read only.
static void probe_login(void) {
    static uint64_t obj, last = ~0ull;
    if (obj && stall_u64(obj) != g_base + ADDR_LOGIN_MANAGER_VTABLE)
        obj = 0, last = ~0ull;
    if (!obj && !(obj = find_object(g_base + ADDR_LOGIN_MANAGER_VTABLE, 0)))
        return;
    uint64_t state = stall_u32(obj + ADDR_LOGIN_STATE);
    if (state == last)
        return;
    last = state;
    char name[40] = "?";
    if (state < 10)
        read_cstr(stall_u64(g_base + ADDR_LOGIN_STATE_NAMES + 8 * state), name, sizeof(name));
    rs_log("OrbiSkate: [+%lu ms] login manager 0x%lx: state +0x68 = %lu (%s), client state %lu", elapsed_ms(),
           (unsigned long)obj, (unsigned long)state, name, (unsigned long)(g_client ? stall_u32(g_client + ADDR_CLIENT_STATE) : ~0ull));
}

static void probe_load_screen(void) {
    static uint64_t obj, last_sum;
    uint64_t vt = g_base + ADDR_LOAD_SCREEN_VTABLE;
    if (obj && stall_u64(obj) != vt) {
        rs_log("OrbiSkate: [+%lu ms] load screen 0x%lx gone", elapsed_ms(), (unsigned long)obj);
        obj = 0;
    }
    if (!obj && (!g_client || stall_u32(g_client + ADDR_CLIENT_STATE) != 13))
        return;
    if (!obj && (obj = find_object(vt, vt + 0x98))) // ponytail: full RW scan every 5 s in state 13 until found
        rs_log("OrbiSkate: [+%lu ms] load screen object at 0x%lx", elapsed_ms(), (unsigned long)obj);
    if (!obj)
        return;
    uint64_t sum = 0, b = stall_u64(obj + 0x20), e = stall_u64(obj + 0x28);
    for (uint64_t k = 0x10; k < 0xb8; k += 8)
        sum = sum * 31 + stall_u64(obj + k);
    if (e > b && e - b < 0x58 * 64)
        for (uint64_t k = 0; k < 0x58; k += 8)
            sum = sum * 31 + stall_u64(e - 0x58 + k);
    // Client side of the spawn after state 13 (notes/re/runtime_client_tick.md): player +0x80, spawn phase M+0x3978.
    uint64_t player = g_client ? stall_u64(g_client + 0x80) : ~0ull;
    uint64_t phase = g_client ? stall_u32(stall_u64(g_client + 0xc8) + 0x3978) : ~0ull;
    // Local-profile readiness the PC port answers locally (notes/re/00_offline_inventory.md #4, #5, #10).
    uint64_t ctx = g_client ? stall_u64(g_client + ADDR_CLIENT_CONTEXT) : 0;
    uint64_t ent = ctx + stall_u32(g_base + ADDR_CONTEXT_ENTITLEMENTS_OFFSET);
    uint64_t pe = ctx + stall_u32(g_base + ADDR_CONTEXT_PLAY_EVENTS_OFFSET);
    uint64_t arr = stall_u64(stall_u64(g_base + ADDR_LOADOUT_MANAGER) + ADDR_LOADOUT_ARRAY);
    uint64_t ready[5] = {stall_u8(ent + ADDR_ENTITLEMENTS_PRESENT), stall_u8(ent + ADDR_ENTITLEMENTS_READY),
                         stall_u8(pe + ADDR_PLAY_EVENTS_PRESENT), stall_u8(pe + ADDR_PLAY_EVENTS_READY),
                         arr == ~0ull ? ~0ull : stall_u32(arr - 4) & 0x7fffffff};
    sum = sum * 31 + player;
    sum = sum * 31 + phase;
    for (int k = 0; k < 5; k++)
        sum = sum * 31 + ready[k];
    if (sum == last_sum)
        return;
    last_sum = sum;
    rs_log("OrbiSkate: [+%lu ms] load screen: client player +0x80 = 0x%lx, spawn phase [[client+0xc8]+0x3978] = 0x%lx",
           elapsed_ms(), (unsigned long)player, (unsigned long)phase);
    rs_log("OrbiSkate: [+%lu ms] profile: entitlements present %lu ready (+0x220) %lu, play-events present %lu ready (+0xc8) %lu, "
           "loadout count %lu", elapsed_ms(), (unsigned long)ready[0], (unsigned long)ready[1], (unsigned long)ready[2],
           (unsigned long)ready[3], (unsigned long)ready[4]);
    rs_log("OrbiSkate: [+%lu ms] load screen: state +0x18 = %lu, infos %lu, last info state = 0x%lx, reason +0x88 = 0x%lx, "
           "config +0x40 = 0x%lx (+0x3c = 0x%lx), +0x70 = 0x%lx, +0x78 = 0x%lx, client state %lu",
           elapsed_ms(), (unsigned long)stall_u32(obj + 0x18), (unsigned long)(e > b ? (e - b) / 0x58 : 0),
           (unsigned long)(e > b ? stall_u32(e - 0x58) : ~0ull), (unsigned long)stall_u32(obj + 0x88),
           (unsigned long)stall_u64(obj + 0x40), (unsigned long)stall_u8(stall_u64(obj + 0x40) + 0x3c),
           (unsigned long)stall_u64(obj + 0x70), (unsigned long)stall_u64(obj + 0x78),
           (unsigned long)(g_client ? stall_u32(g_client + ADDR_CLIENT_STATE) : ~0ull));
    dump_bytes("load screen +0x00", obj, 0x60);
    dump_bytes("load screen +0x60", obj + 0x60, 0x58);
    if (e > b && e - b < 0x58 * 64)
        dump_bytes("last info", e - 0x58, 0x58);
}

static void probe_state9(void) {
    static const char *const names[] = {
        "connection",          "connection vtable (Ghidra)", "connection busy fn [+0x48] (Ghidra)",
        "client +0x408",       "client +0x440",              "client +0x1c4",
        "pending states",      "entitlements present",       "entitlements ready (+0x220)",
        "play-events present", "play-events ready (+0xc8)",  "loadout array count",
        "connection status (+0x120)", "connection id (+0x124)", "client +0x4a8..+0x4ab (u32)",
        "server launcher [client+0xd0] vtable (Ghidra)",
        "client +0x188",       "first pending state",        "state listeners",
        "listener 0 vtable (Ghidra)", "listener 0 accept fn [+0] (Ghidra)",
        "listener 1 vtable (Ghidra)", "listener 1 accept fn [+0] (Ghidra)",
        "listener 2 vtable (Ghidra)", "listener 2 accept fn [+0] (Ghidra)",
        "listener 3 vtable (Ghidra)", "listener 3 accept fn [+0] (Ghidra)",
        "client +0x80 (player, listener 0 needs != 0)", "client +0x190", "spawn phase [[client+0xc8]+0x3978]",
        "launcher list count (listener 1)",
        "launcher item 0 vtable (Ghidra)", "launcher item 0 fn [+0x78] (Ghidra)",
        "launcher item 1 vtable (Ghidra)", "launcher item 1 fn [+0x78] (Ghidra)",
        "launcher item 2 vtable (Ghidra)", "launcher item 2 fn [+0x78] (Ghidra)",
        "phase 3 (a): M+0x3948 | M+0x3968", "phase 3 (b): M+0x392d", "phase 3 (b): P+0x144",
        "phase 3 (b): P vtable (Ghidra)", "phase 3 (b): P fn [+0xc8] (Ghidra)",
        "phase 3 (c): M+0x40 list items", "phase 3 (c): items not done (+0x30 == 0)",
        "phase 3 (e): [0x0d4d9280] vtable (Ghidra)", "phase 3 (e): [0x0d4d9280] fn [+0x40] (Ghidra)",
        "phase 4: P fn [+0xd0] (Ghidra)",
        "phase 3 (b): flags 0x0d2fc074..77 (u32, (b) passes if byte 77 != 0 or byte 75 == 0)",
        "phase 3 (e): [gate+0xff24] (passes if == 2)", "phase 4: gate fn [+0x38] (Ghidra)",
        "server phase M+0x3980 (baselines sent at 3)", "client ghost level id (~0 = absent)",
        "server ghost level id (~0 = absent)", "server: connections waiting for baseline (+0x7cc4)",
        "server: connections with baseline (+0x893c)", "server +0x21b8 (send at once if != 0)", "client ghost +0x7c80",
    };
    enum { N = sizeof(names) / sizeof(names[0]) };
    static uint64_t last[N];
    static int primed;
    uint64_t client = g_client, v[N];
    if (!client || stall_u32(client + ADDR_CLIENT_STATE) != 9)
        return;
    uint64_t ctx = stall_u64(client + ADDR_CLIENT_CONTEXT);
    uint64_t conn = stall_u64(ctx + stall_u32(g_base + ADDR_CONTEXT_CONNECTION_OFFSET));
    uint64_t vt = stall_u64(conn);
    uint64_t ent = ctx + stall_u32(g_base + ADDR_CONTEXT_ENTITLEMENTS_OFFSET);
    uint64_t pe = ctx + stall_u32(g_base + ADDR_CONTEXT_PLAY_EVENTS_OFFSET);
    uint64_t arr = stall_u64(stall_u64(g_base + ADDR_LOADOUT_MANAGER) + ADDR_LOADOUT_ARRAY);
    v[0] = conn;
    v[1] = ghidra(vt);
    v[2] = ghidra(stall_u64(vt + ADDR_CONNECTION_BUSY_SLOT));
    v[3] = stall_u8(client + 0x408);
    v[4] = stall_u8(client + 0x440);
    v[5] = stall_u8(client + 0x1c4);
    v[6] = stall_u32(client + ADDR_CLIENT_PENDING_STATES);
    v[7] = stall_u8(ent + ADDR_ENTITLEMENTS_PRESENT);
    v[8] = stall_u8(ent + ADDR_ENTITLEMENTS_READY);
    v[9] = stall_u8(pe + ADDR_PLAY_EVENTS_PRESENT);
    v[10] = stall_u8(pe + ADDR_PLAY_EVENTS_READY);
    v[11] = arr == ~0ull ? ~0ull : stall_u32(arr - 4) & 0x7fffffff;
    v[12] = stall_u32(conn + 0x120);
    v[13] = stall_u32(conn + 0x124);
    v[14] = stall_u32(client + 0x4a8);
    v[15] = ghidra(stall_u64(stall_u64(client + 0xd0)));
    v[16] = stall_u8(client + 0x188);
    v[17] = stall_u32(stall_u64(client + 0xe0) + 0x10);
    // Listeners asked before a pending state is applied: [client+0x3e8, +0x3f0), vtable[0](l, client, cur, next) (0x06760e90).
    uint64_t lb = stall_u64(client + 0x3e8), le = stall_u64(client + 0x3f0);
    v[18] = le >= lb && lb != ~0ull ? (le - lb) / 8 : ~0ull;
    for (int i = 0; i < 4; i++) {
        uint64_t l = v[18] != ~0ull && (uint64_t)i < v[18] ? stall_u64(lb + 8 * (uint64_t)i) : 0, lvt = l ? stall_u64(l) : 0;
        v[19 + 2 * i] = ghidra(lvt);
        v[20 + 2 * i] = lvt ? ghidra(stall_u64(lvt)) : 0;
    }
    // Listener 0 (0x06769640, client secondary base) accepts 9 -> 10 only if client+0x80 != 0; client+0x80 is copied from
    // client+0x190 at spawn phase 6 of the tick (0x067607e6). Listener 1 (0x0108d690) asks every item of the launcher list
    // [[launcher]..] vtable[+0x78]; launcher = listener 1 - 0x2f8 (0x0108d690 reads [param - 0x2f8]).
    v[27] = stall_u64(client + 0x80);
    v[28] = stall_u64(client + 0x190);
    v[29] = stall_u32(stall_u64(client + 0xc8) + 0x3978);
    uint64_t l1 = v[18] != ~0ull && v[18] > 1 ? stall_u64(lb + 8) : 0, list = l1 ? stall_u64(l1 - 0x2f8) : 0;
    uint64_t ib = list ? stall_u64(list) : 0, ie = list ? stall_u64(list + 8) : 0;
    v[30] = ib && ie >= ib ? (ie - ib) / 8 : ~0ull;
    for (int i = 0; i < 3; i++) {
        uint64_t it = v[30] != ~0ull && (uint64_t)i < v[30] ? stall_u64(ib + 8 * (uint64_t)i) : 0, ivt = it ? stall_u64(it) : 0;
        v[31 + 2 * i] = ghidra(ivt);
        v[32 + 2 * i] = ivt ? ghidra(stall_u64(ivt + 0x78)) : 0;
    }
    // Spawn phase 3 -> 4 (tick 0x067604f9..0x067605cf), M = [client+0xc8], P = [client+0x190]:
    // (a) if M+0x3948 | M+0x3968: FUN_091affc0([0x0d51c838], M+0x3930); (b) if M+0x392d or P+0x144: P->vtable[+0xc8]();
    // (c) FUN_0616ca40(P+0xe8, M, ...): 0 while an item of the list M+0x40 has byte +0x30 == 0; (e) [0x0d4d9280]->vtable[+0x40]().
    uint64_t m = stall_u64(client + 0xc8), pl = v[28], pvt = stall_u64(pl);
    v[37] = stall_u32(m + 0x3948) | stall_u32(m + 0x3968);
    v[38] = stall_u8(m + 0x392d);
    v[39] = stall_u8(pl + 0x144);
    v[40] = ghidra(pvt);
    v[41] = ghidra(stall_u64(pvt + 0xc8));
    uint64_t items = 0, pending = 0;
    for (uint64_t it = stall_u64(m + 0x40); it != m + 0x40 && it != ~0ull && items < 4096; it = stall_u64(it), items++)
        if (stall_u8(it + 0x30) == 0)
            pending++;
    v[42] = items;
    v[43] = pending;
    uint64_t sys = stall_u64(g_base + ADDR_SPAWN_GATE_SYSTEM), svt = stall_u64(sys);
    v[44] = ghidra(svt);
    v[45] = ghidra(stall_u64(svt + 0x40));
    v[46] = ghidra(stall_u64(pvt + 0xd0));
    v[47] = stall_u32(g_base + ADDR_SPAWN_BASELINE_FLAGS);
    v[48] = stall_u32(sys + 0xff24);
    v[49] = ghidra(stall_u64(svt + 0x38));
    // Baseline handshake: client sends 0x374c6ead with its level id, the server (same id) queues the connection and its
    // phase 3 (FUN_06823440 on M+0x3980) sends 0x29a75d1a, whose last batch sets byte 75 = 0 on the client.
    uint64_t cg = g_base + ADDR_CLIENT_GHOST_MANAGER, sg = g_base + ADDR_SERVER_GHOST_MANAGER;
    v[50] = stall_u32(m + 0x3980);
    v[51] = ghost_level_id(cg);
    v[52] = ghost_level_id(sg);
    v[53] = stall_u32(sg + 0x7cc4);
    v[54] = stall_u32(sg + 0x893c);
    v[55] = stall_u64(sg + 0x21b8);
    v[56] = stall_u32(cg + 0x7c80);
    static int details;
    if (!details) {
        details = 1;
        probe_state9_details(ib, ie, m);
        probe_pending_ghosts(g_base + ADDR_CLIENT_GHOST_MANAGER);
    }
    for (int i = 0; i < N; i++)
        if (!primed || v[i] != last[i])
            rs_log("OrbiSkate: [+%lu ms] state 9: %s = 0x%lx", elapsed_ms(), names[i], (unsigned long)v[i]);
    memcpy(last, v, sizeof(last));
    primed = 1;
}

#define RS_WATCH_START_DELAY_US (60u * 1000u * 1000u) // stay silent while the game initializes
#define RS_WATCH_PERIOD_US 500000u
#define RS_WATCH_MAX_MS (10u * 60u * 1000u)
#define RS_WATCH_HEARTBEAT_MS 30000u

// Read-only watcher: polls backend_services until it becomes non-null (or 10 min).
// expr_trace=1: read-only census of the expression graphs the game runs once our level is in state 13 (the front-end panel
// waits on one of them). The expression hooks count each (resource key, entry pc); the watcher logs each new graph once with
// the module pointers found along its bytecode, then every 5 s the graphs that ran. Bytecode layout from
// rs_execute_expression (notes/re/profile_onboarding_starter.md): code = resource + align4([+0x24] +
// align16(([+0x3e] + [+0x40] + [+0x42]) * 4 + 0x5f)); instruction dword = opcode | next pc << 8; native calls take the
// function pointer at instruction + 4.
#define RS_TRACE_SLOTS 512u
typedef struct {
    volatile uint32_t key, count, pc;
    volatile uint64_t resource;
    uint32_t logged, seen;
} TraceSlot;
static TraceSlot g_trace[RS_TRACE_SLOTS];
static volatile int g_trace_on; // set by the client tick once our level is in state 13

static void trace_expression(uint64_t vm, uint32_t pc) {
    if (!g_trace_on)
        return;
    uint64_t current = *(const volatile uint64_t *)(vm + ADDR_VM_RESOURCE);
    uint32_t key = current ? *(const volatile uint32_t *)(current + ADDR_EXPRESSION_KEY) : 0;
    if (!key)
        return;
    for (uint32_t i = 0, h = (key * 2654435761u) >> 23; i < 32; i++) { // ponytail: fixed table, full = graph dropped
        TraceSlot *t = &g_trace[(h + i) % RS_TRACE_SLOTS];
        if (t->key == key || (!t->key && __sync_bool_compare_and_swap(&t->key, 0, key))) {
            t->resource = current;
            t->pc = pc;
            __sync_fetch_and_add(&t->count, 1);
            return;
        }
    }
}

static uint64_t expression_code(uint64_t res) {
    uint64_t locals = (stall_u32(res + 0x3e) & 0xffff) + (stall_u32(res + 0x40) & 0xffff) + (stall_u32(res + 0x42) & 0xffff);
    return res + ((stall_u32(res + 0x24) + ((locals * 4 + 0x5f) & ~0xfull) + 3) & ~3ull);
}

// Follows the next-pc chain from pc (fall-through only) and appends the module pointers met at instruction + 4.
static int trace_natives(uint64_t code, uint32_t pc, char *out, size_t n, int len) {
    for (int step = 0; step < 512 && len < (int)n - 16; step++) {
        uint64_t w = stall_u32(code + pc), f = stall_u64(code + pc + 4);
        if (w == ~0ull)
            break;
        char hex[24];
        snprintf(hex, sizeof(hex), " %lx", (unsigned long)ghidra(f));
        if (f >= g_base && f < g_base + ADDR_TEXT_SIZE && !strstr(out, hex)) // ponytail: dedup by substring, diagnostic only
            len += snprintf(out + len, n - len, "%s", hex);
        uint32_t next = (uint32_t)w >> 8;
        if (next <= pc) // back edge or end
            break;
        pc = next;
    }
    return len < (int)n - 32 ? len : (int)n - 32; // room left for the " | from pc:" part
}

static void probe_expressions(void) {
    char line[480];
    int len = 0, shown = 0;
    for (uint32_t i = 0; i < RS_TRACE_SLOTS; i++) {
        TraceSlot *t = &g_trace[i];
        uint64_t res = t->resource;
        if (!t->key || !res || t->logged)
            continue;
        t->logged = 1;
        uint64_t code = expression_code(res);
        int l = snprintf(line, sizeof(line), "OrbiSkate: [+%lu ms] expr new 0x%08x res 0x%lx layout %lu %lu %lu %lu entry pc %u natives:",
                         elapsed_ms(), t->key, (unsigned long)res, (unsigned long)stall_u32(res + 0x20),
                         (unsigned long)stall_u32(res + 0x24), (unsigned long)stall_u32(res + 0x28),
                         (unsigned long)stall_u32(res + 0x2c), t->pc);
        l = trace_natives(code, 0, line, sizeof(line), l);
        if (t->pc)
            l = trace_natives(code, t->pc, line, sizeof(line), l + snprintf(line + l, sizeof(line) - l, " | from pc:"));
        rs_log("%s", line);
    }
    for (uint32_t i = 0; i < RS_TRACE_SLOTS; i++) {
        TraceSlot *t = &g_trace[i];
        uint32_t c = t->count;
        if (!t->key || c == t->seen)
            continue;
        len += snprintf(line + len, sizeof(line) - len, " %08x:%u@%u", t->key, c - t->seen, t->pc);
        t->seen = c;
        if (++shown % 12 == 0) {
            rs_log("OrbiSkate: [+%lu ms] expr ran (key:runs@last pc):%s", elapsed_ms(), line);
            len = 0;
        }
    }
    if (len)
        rs_log("OrbiSkate: [+%lu ms] expr ran (key:runs@last pc):%s", elapsed_ms(), line);
}

// Diagnostic only, never started: its probes (probe_login, probe_load_screen) scan all RW memory every 5 s until found,
// a stutter every ~5.5 s in game, and the first build with it left the game on a black screen at 0 fps.
// Start it from do_plugin_init by hand when debugging.
__attribute__((unused)) static void *watch_thread(void *arg) {
    unsigned long last_beat = 0, last_scan = 0, last_calls = 0, last_stall = 0;
    int validated = 0;
    int scan_enabled = cfg_enabled("scan_menu");
    uint64_t last_id = 0;
    sceKernelUsleep(RS_WATCH_START_DELAY_US); // first build started at once and froze the game (black screen)
    g_watcher_started = 1;
    rs_log("OrbiSkate: [+%lu ms] watcher started", elapsed_ms());
    probe_playgo();
    while (elapsed_ms() < RS_WATCH_MAX_MS) {
        uint64_t v = 0;
        if (!read_u64(g_base + ADDR_ENGINE_BACKEND_SERVICES, &v)) {
            rs_log("OrbiSkate: backend_services slot unreadable, watcher stops");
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
            rs_log("OrbiSkate: [+%lu ms] platform id cache = 0x%lx (null sentinel 0x%lx, fake 0x%x)", elapsed_ms(),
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
        if (elapsed_ms() - last_stall >= RS_STALL_PERIOD_MS) {
            last_stall = elapsed_ms();
            probe_state9();
            probe_load_screen();
            probe_login();
            if (g_trace_on)
                probe_expressions();
        }
        if ((g_menu_hook_installed || g_exec_hook_installed) && elapsed_ms() - last_calls >= RS_MENU_COUNTER_PERIOD_MS) {
            last_calls = elapsed_ms();
            rs_log("OrbiSkate: [+%lu ms] menu_expression calls: %lu (graphs %zu), execute calls: %lu", last_calls,
                   (unsigned long)g_menu_calls, (size_t)g_menu_graph_count, (unsigned long)g_exec_calls);
        }
        if (v != 0) {
            sceKernelUsleep(RS_WATCH_PERIOD_US);
            continue;
        }
        if (elapsed_ms() - last_beat >= RS_WATCH_HEARTBEAT_MS) {
            last_beat = elapsed_ms();
            rs_log("OrbiSkate: [+%lu ms] backend_services still 0", last_beat);
        }
        sceKernelUsleep(RS_WATCH_PERIOD_US);
    }
    rs_log("OrbiSkate: [+%lu ms] watcher stops (10 min limit)%s", elapsed_ms(),
           validated ? "" : ", backend_services never became non-null");
    return NULL;
}

// Read-only check of every patch site: logs match/mismatch, writes nothing.
static void verify_sites(void) {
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
// original protection restored), reads it back. Any mismatch: nothing is written.
static void apply_patch(const char *name, const char *key, uintptr_t target, const uint8_t *expected,
                        size_t expected_len, uintptr_t expected_at, const uint8_t *patch, size_t patch_len) {
    if (!cfg_enabled(key)) {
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
    int32_t r1 = sceKernelMprotect((void *)page, RS_PAGE_SIZE, VM_PROT_ALL);
    if (r1 != 0) {
        rs_log("OrbiSkate: %s: mprotect(RWX) failed 0x%x, nothing patched", name, r1);
        return;
    }
    memcpy((void *)target, patch, patch_len);
    int32_t r2 = sceKernelMprotect((void *)page, RS_PAGE_SIZE, orig_prot);
    rs_log("OrbiSkate: %s: written, mprotect restore = 0x%x, read back %s", name, r2,
           memcmp((const void *)target, patch, patch_len) == 0 ? "matches" : "DIFFERS");
}

// Experimental (option C): make sceNpGetAccountIdA(userId, &id) succeed with a fake id. Overwrites the first 10 bytes of the
// import stub with `mov qword [rsi], imm32 ; xor eax, eax ; ret`.
static void patch_np_account_id(void) {
    uint8_t patch[10] = {0x48, 0xc7, 0x06, 0, 0, 0, 0, 0x31, 0xc0, 0xc3};
    uint32_t id = RS_FAKE_NP_ACCOUNT_ID;
    memcpy(&patch[3], &id, sizeof(id)); // imm32, sign-extended to 64 bits (id < 0x80000000)
    uintptr_t stub = g_base + ADDR_NP_GET_ACCOUNT_ID_A_STUB;
    apply_patch("patch_np", "patch_np", stub, ADDR_NP_GET_ACCOUNT_ID_A_STUB_BYTES,
                sizeof(ADDR_NP_GET_ACCOUNT_ID_A_STUB_BYTES), stub, patch, sizeof(patch));
}

// Experimental (option B): `je` -> `jmp` after the allocation of the login manager in rs_backend_services_ctor, as if the
// allocation had failed (no constructor, null service registered).
static void patch_login_manager(void) {
    uintptr_t ctx = g_base + ADDR_LOGIN_ALLOC_CONTEXT;
    const uint8_t patch[1] = {0xeb};
    apply_patch("patch_login", "patch_login", ctx + ADDR_LOGIN_ALLOC_JE_INDEX,
                ADDR_LOGIN_ALLOC_CONTEXT_BYTES, sizeof(ADDR_LOGIN_ALLOC_CONTEXT_BYTES), ctx, patch, sizeof(patch));
}

static const AddrSite *find_site(const char *name) {
    for (size_t i = 0; i < sizeof(ADDR_SITES) / sizeof(ADDR_SITES[0]); i++)
        if (strcmp(ADDR_SITES[i].name, name) == 0)
            return &ADDR_SITES[i];
    return NULL;
}

// Returns the function at site `name` if its bytes match, else 0.
static uint64_t checked_function(const char *name) {
    const AddrSite *site = find_site(name);
    uintptr_t at = site ? g_base + site->offset : 0;
    if (!site || !readable(at, site->length, NULL, NULL) || memcmp((const void *)at, site->bytes, site->length) != 0) {
        rs_log("OrbiSkate: %s: no address or bytes MISMATCH", name);
        return 0;
    }
    return at;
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
    if (!cfg_enabled("patch_flow")) {
        rs_log("OrbiSkate: patch_flow disabled (patch_flow=0)");
        return;
    }
    const uint8_t zero[1] = {0x00};
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++) {
        const AddrSite *site = find_site(targets[i].site);
        if (!site)
            continue;
        uintptr_t at = g_base + site->offset;
        apply_patch(targets[i].site, "patch_flow", at + targets[i].imm_offset, site->bytes, site->length, at,
                    zero, sizeof(zero));
    }
}

// patch_readiness=1: ReSkate's character readiness, `if (p && p[0x99]) return 1; return !OnlineEnabled();`, is always
// true offline. On PS4 the `!OnlineEnabled()` part is folded to 0 (notes/re/global_offline_online_enabled.md, site
// "character readiness"), so make the 3 copies answer 1: the native returns it, the two Flow adapters store it.
static void patch_readiness(void) {
    static const uint8_t ret1[] = {0xb0, 0x01, 0xc3};                              // mov al,1; ret
    static const uint8_t args1[] = {0x48, 0x8b, 0x06, 0xc6, 0x00, 0x01, 0xc3};    // mov rax,[rsi]; mov byte [rax],1; ret
    static const uint8_t out1[] = {0xc6, 0x07, 0x01, 0xc3};                        // mov byte [rdi],1; ret
    static const struct {
        const char *site;
        const uint8_t *patch;
        size_t len;
    } targets[] = {
        {"character_readiness_native", ret1, sizeof(ret1)},
        {"character_readiness_args", args1, sizeof(args1)},
        {"character_readiness_out", out1, sizeof(out1)},
    };
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++) {
        const AddrSite *site = find_site(targets[i].site);
        if (!site)
            continue;
        uintptr_t at = g_base + site->offset;
        apply_patch(targets[i].site, "patch_readiness", at, site->bytes, site->length, at, targets[i].patch, targets[i].len);
    }
}

// async_prepare=1: ReSkate's async prepare character, "Missing DingoAmpCharacterLoadout" -> success when OnlineEnabled is false.
// On PC offline the AMP services are not registered, so the loadout is missing; on PS4 they are, so the loadout object exists
// but is never ready (+0x98) and the native waits for AMP. Send the three branches to the game's own success path 0x02ef04d4
// (notes/re/global_offline_online_enabled.md, site "async prepare character").
static void patch_async_prepare(void) {
    static const uint8_t je_backend[6] = {0x0f, 0x84, 0x1e, 0x00, 0x00, 0x00}; // 0x02ef04b0: je 0x02ef04d4
    static const uint8_t je_loadout[6] = {0x0f, 0x84, 0x0d, 0x00, 0x00, 0x00}; // 0x02ef04c1: je 0x02ef04d4
    static const uint8_t nop6[6] = {0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00};        // 0x02ef04ce: fall through to 0x02ef04d4
    static const struct {
        const char *site;
        const uint8_t *patch;
    } targets[] = {
        {"async_prepare_je_backend", je_backend},
        {"async_prepare_je_loadout", je_loadout},
        {"async_prepare_je_pending", nop6},
    };
    const AddrSite *fn = find_site("async_prepare_character");
    if (cfg_enabled("async_prepare") &&
        (!fn || memcmp((const void *)(g_base + fn->offset), fn->bytes, fn->length) != 0)) {
        rs_log("OrbiSkate: async_prepare: function bytes MISMATCH, nothing patched");
        return;
    }
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++) {
        const AddrSite *site = find_site(targets[i].site);
        if (!site)
            continue;
        uintptr_t at = g_base + site->offset;
        apply_patch(targets[i].site, "async_prepare", at, site->bytes, site->length, at, targets[i].patch, 6);
    }
}

#define RS_MENU_MAX_GRAPHS 2048 // 200 was reached ~59 s in, before the failure screen

typedef void (*menu_expression_fn)(void *, uint64_t, uint64_t, uint64_t, uint64_t, void *);
typedef void (*menu_execute_fn)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);

static Detour g_menu_detour, g_exec_detour;

// Set of graphs already logged (per hook), guarded by a spin lock.
typedef struct {
    uintptr_t graphs[RS_MENU_MAX_GRAPHS];
    volatile size_t count;
    volatile int lock;
} GraphSet;
static GraphSet g_menu_set, g_exec_set;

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

static int graph_is_new(GraphSet *set, uint64_t graph) {
    int is_new = 0;
    while (__sync_lock_test_and_set(&set->lock, 1))
        ;
    size_t n = set->count, i = 0;
    while (i < n && set->graphs[i] != graph)
        i++;
    if (i == n && n < RS_MENU_MAX_GRAPHS) {
        set->graphs[n] = graph;
        set->count = n + 1;
        is_new = 1;
    }
    __sync_lock_release(&set->lock);
    return is_new;
}

// Logs a graph seen for the first time: pointers at +0x38/+0x58/+0x60/+0x68 and whether one leads to the failure header.
static void log_new_graph(const char *who, GraphSet *set, uint64_t graph, uintptr_t ret, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5) {
    rs_log("OrbiSkate: [+%lu ms] %s NEW graph #%zu: graph=0x%lx ret=0x%lx (Ghidra 0x%lx) a2=0x%lx a3=0x%lx a4=0x%lx a5=0x%lx",
           elapsed_ms(), who, (size_t)set->count, (unsigned long)graph, (unsigned long)ret,
           (unsigned long)(ret - g_base + 0x1000000), (unsigned long)a2, (unsigned long)a3, (unsigned long)a4,
           (unsigned long)a5);
    dump_bytes("graph", graph, 128);
    static const unsigned offs[4] = {0x38, 0x58, 0x60, 0x68};
    for (int k = 0; k < 4; k++) {
        uint64_t p = 0;
        if (!read_u64(graph + offs[k], &p)) {
            rs_log("OrbiSkate:   graph+0x%x: unreadable", offs[k]);
            continue;
        }
        const char *m = points_to_header(p);
        uint64_t size = 0;
        if (offs[k] == 0x38)
            read_u64(graph + 0x40, &size);
        rs_log("OrbiSkate:   graph+0x%x = 0x%lx%s%s", offs[k], (unsigned long)p, m ? "  <== FAILURE HEADER via " : "",
               m ? m : "");
        if (offs[k] == 0x38) {
            rs_log("OrbiSkate:   graph+0x40 (bytecode size?) = 0x%lx", (unsigned long)size);
            dump_bytes("block at +0x38", (uintptr_t)p, 48); // compare with ADDR_MENU_SESSION_FAILURE_HEADER at block+0x10
        }
    }
}

// Hook of rs_menu_expression (Ghidra 0x064e6e60): this[1] is the graph. Calls the original unchanged.
static void menu_expression_hook(void *self, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, void *observer) {
    __sync_fetch_and_add(&g_menu_calls, 1);
    uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    uint64_t graph = 0;
    if (read_u64((uintptr_t)self + 8, &graph) && graph && graph_is_new(&g_menu_set, graph)) {
        g_menu_graph_count = g_menu_set.count;
        log_new_graph("menu_expression", &g_menu_set, graph, ret, a2, a3, a4, a5);
    }
    ((menu_expression_fn)g_menu_detour.StubPtr)(self, a2, a3, a4, a5, observer);
}

// Hook of rs_menu_expression_execute (Ghidra 0x064e60d0), shared by every menu_expression instantiation: arg 1 is the graph.
static void menu_execute_hook(uint64_t graph, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    __sync_fetch_and_add(&g_exec_calls, 1);
    uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    if (graph && graph_is_new(&g_exec_set, graph))
        log_new_graph("execute", &g_exec_set, graph, ret, a2, a3, a4, a5);
    ((menu_execute_fn)g_exec_detour.StubPtr)(graph, a2, a3, a4, a5);
}

// Opt-in logging hook with the SDK Detour (14-byte absolute jump). The SDK copies the displaced instructions without
// relocating them, so they must be free of RIP-relative operands (checked against `displaced` below).
static void install_logging_hook(const char *name, const char *site_name, Detour *det, void *hook,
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
        rs_log("OrbiSkate: %s: unexpected displaced size %zu (want %zu), restoring", name, det->StubSize - 14, displaced_len);
        Detour_RestoreFunction(det);
        return;
    }
    *installed = 1;
    rs_log("OrbiSkate: %s installed at 0x%lx, hook %p, stub %p, displaced %zu bytes", name, (unsigned long)at, hook, stub,
           det->StubSize - 14);
    dump_bytes("trampoline (stub)", (uintptr_t)stub, det->StubSize);
    dump_bytes("patched function start", at, 16);
}

typedef void (*async_prepare_fn)(uint64_t, uint64_t);
static Detour g_async_detour;
static volatile int g_async_hook_installed;
static void async_prepare_hook(uint64_t a1, uint64_t a2) {
    static volatile uint32_t calls;
    uint32_t n = __sync_add_and_fetch(&calls, 1);
    if (n <= 10)
        rs_log("OrbiSkate: [+%lu ms] async_prepare: rs_flow_async_prepare_character call #%u from Ghidra 0x%lx", elapsed_ms(), n,
               (unsigned long)ghidra((uint64_t)__builtin_return_address(0)));
    ((async_prepare_fn)g_async_detour.StubPtr)(a1, a2);
}

static void hook_async_prepare(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0xa8  (20 bytes, no RIP use)
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xa8, 0x00, 0x00, 0x00};
    install_logging_hook("log_async_prepare", "async_prepare_character", &g_async_detour, (void *)async_prepare_hook, displaced,
                         sizeof(displaced), &g_async_hook_installed);
}

static void hook_menu_expression(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r12; push rbx; cmp byte [rdi+0x28],0  (15 bytes, no RIP use)
    static const uint8_t displaced[15] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56,
                                          0x41, 0x54, 0x53, 0x80, 0x7f, 0x28, 0x00};
    install_logging_hook("hook_menu", "menu_expression", &g_menu_detour, (void *)menu_expression_hook,
                         displaced, sizeof(displaced), &g_menu_hook_installed);
}

// session_fail_bam=1, ReSkate's menu_entry_hook (inventory #6, notes/re/runtime_menu_session_failure.md): on the splash, the
// Flow_Splash OnBegin graph that shows ID_SESSION_JOIN_FAIL (40-byte header at [graph+0x38]+0x10, seen through
// rs_menu_expression_execute in run 413) is not run; the client tick requests DingoLevel_Root + BAM_LevelRoot instead.
static volatile int g_on_splash, g_session_fail_seen;
// Every caller of rs_menu_expression_execute then calls rs_menu_expression_publish with the same second argument (1.29:
// the 13 callers, including rs_menu_expression 0x5d27db0 = PC menu_expression). ReSkate skips the whole menu_expression;
// skipping only execute left the session-join dialog (runs 449-454): its publish is skipped as well.
static volatile uint64_t g_session_fail_publish;
typedef uint64_t (*menu_publish_fn)(uint64_t, uint64_t, uint64_t);
static Detour g_publish_menu_detour;
static volatile int g_publish_menu_installed;

static uint64_t session_fail_publish_hook(uint64_t a1, uint64_t a2, uint64_t a3) {
    if (a2 && __sync_bool_compare_and_swap(&g_session_fail_publish, a2, 0)) {
        rs_log("OrbiSkate: [+%lu ms] session_fail_bam: failure graph publish skipped", elapsed_ms());
        return 0;
    }
    return ((menu_publish_fn)g_publish_menu_detour.StubPtr)(a1, a2, a3);
}

static void session_fail_execute_hook(uint64_t graph, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    static volatile uint32_t matches;
    uint64_t block = graph ? *(const volatile uint64_t *)(graph + 0x38) : 0;
    if (block && *(const volatile uint32_t *)(block + 0x10) == 0x59a08847u) {
        int full = memcmp((const void *)(block + 0x10), ADDR_MENU_SESSION_FAILURE_HEADER,
                          sizeof(ADDR_MENU_SESSION_FAILURE_HEADER)) == 0;
        int skip = full;
        uint32_t n = __sync_add_and_fetch(&matches, 1);
        if (n <= 20) // diagnostic: every pass of the failure graph (or a same-hash variant), once the 20 first
            rs_log("OrbiSkate: [+%lu ms] session_fail_bam: failure graph pass #%u graph 0x%lx block 0x%lx header %s, splash %d, %s, "
                   "from Ghidra 0x%lx (a2 0x%lx a3 0x%lx a4 0x%lx)", elapsed_ms(), n, (unsigned long)graph, (unsigned long)block,
                   full ? "full" : "hash only", g_on_splash, skip ? "SKIPPED" : "run", (unsigned long)ghidra((uint64_t)__builtin_return_address(0)),
                   (unsigned long)a2, (unsigned long)a3, (unsigned long)a4);

        if (skip) {
            g_session_fail_publish = a2; // the caller's publish that follows gets the same argument: skipped too
            if (__sync_bool_compare_and_swap(&g_session_fail_seen, 0, 1))
                rs_log("OrbiSkate: [+%lu ms] session_fail_bam: BAM requested from the tick", elapsed_ms());
            return;
        }
    }
    ((menu_execute_fn)g_exec_detour.StubPtr)(graph, a2, a3, a4, a5);
}

static void hook_menu_execute(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0x38  (17 bytes, no RIP use)
    static const uint8_t displaced[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                          0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x38};
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0xf8  (20 bytes, no RIP use)
    static const uint8_t publish[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                        0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xf8, 0x00, 0x00, 0x00};
    if (cfg_enabled("session_fail_bam") && !cfg_enabled("hook_exec")) { // same detour: one or the other
        install_logging_hook("session_fail_bam", "menu_execute", &g_exec_detour, (void *)session_fail_execute_hook, displaced,
                             sizeof(displaced), &g_exec_hook_installed);
        if (find_site("menu_publish"))
            install_logging_hook("session_fail_bam", "menu_publish", &g_publish_menu_detour, (void *)session_fail_publish_hook,
                                 publish, sizeof(publish), &g_publish_menu_installed);
    }
    else
        install_logging_hook("hook_exec", "menu_execute", &g_exec_detour, (void *)menu_execute_hook, displaced,
                             sizeof(displaced), &g_exec_hook_installed);
}

// --- Starter loadout (notes/re/profile_onboarding_starter.md), as ReSkate's initialize_starter_from_expression. ---
// On a new offline profile the pre-spawn configuration never fills the loadout manager. ReSkate borrows the three authored
// templates from the InitRecipeTemplates expression's constants when that expression starts. Here the expression hooks only
// record them; rs_init_starter_loadout is called from the client tick.
#define RS_INIT_RECIPE_TEMPLATES_KEY 0x6ba0e33eu
static const struct {
    const char *name;
    uint32_t key, version;
} RS_STARTER_TEMPLATES[3] = {
    {"CASRecipeTemplate", 2759515148u, 2},
    {"SkateboardRecipeTemplate", 1583459055u, 1},
    {"MiscUserDataRecipeTemplate", 995494888u, 1},
};
typedef void (*execute_expression_fn)(uint64_t, uint32_t);
typedef void (*execute_profiled_expression_fn)(uint64_t, uint32_t, uint64_t);
typedef void (*init_starter_loadout_fn)(uint32_t, const uint64_t *, const uint64_t *);
static Detour g_expr_detour, g_expr_profiled_detour;
static volatile int g_expr_hook_installed, g_expr_profiled_hook_installed;
static volatile int g_starter_state; // 0 waiting, 1 busy, 2 templates recorded, 3 done or refused
static uint64_t g_starter_templates[3];

static int starter_template_ok(uint64_t res, int i, int log) {
    char name[64];
    read_cstr(stall_u64(res + ADDR_TEMPLATE_NAME), name, sizeof(name));
    uint64_t key = stall_u32(res + ADDR_TEMPLATE_KEY), version = stall_u32(res + ADDR_TEMPLATE_VERSION);
    int ok = strcmp(name, RS_STARTER_TEMPLATES[i].name) == 0 && key == RS_STARTER_TEMPLATES[i].key &&
             version == RS_STARTER_TEMPLATES[i].version;
    if (log)
        rs_log("OrbiSkate:   template %d at 0x%lx: type Ghidra 0x%lx, name '%s', key %lu, version %lu: %s", i,
               (unsigned long)res, (unsigned long)ghidra(stall_u64(res + 8)), name, (unsigned long)key,
               (unsigned long)version, ok ? "OK" : "MISMATCH");
    return ok;
}

// Runs for every expression on several threads: the key test reads two fields the VM itself reads next.
static void starter_from_expression(uint64_t vm, uint32_t pc) {
    if (pc || g_starter_state)
        return;
    uint64_t current = *(const volatile uint64_t *)(vm + ADDR_VM_RESOURCE);
    if (!current || *(const volatile uint32_t *)(current + ADDR_EXPRESSION_KEY) != RS_INIT_RECIPE_TEMPLATES_KEY ||
        !__sync_bool_compare_and_swap(&g_starter_state, 0, 1))
        return;
    uint64_t instance = stall_u64(vm + ADDR_VM_INSTANCE), constants = stall_u64(instance + ADDR_INSTANCE_CONSTANTS);
    rs_log("OrbiSkate: [+%lu ms] starter_loadout: InitRecipeTemplates (vm 0x%lx, resource 0x%lx), instance resource 0x%lx, "
           "constants 0x%lx", elapsed_ms(), (unsigned long)vm, (unsigned long)current, (unsigned long)stall_u64(instance),
           (unsigned long)constants);
    dump_bytes("expression layout +0x20", current + ADDR_EXPRESSION_LAYOUT, 40);
    int ok = stall_u64(instance) == current && constants != ~0ull && constants;
    for (int i = 0; ok && i < 3; i++) {
        g_starter_templates[i] = stall_u64(constants + 8 + 8 * i) & ~4ull;
        ok = starter_template_ok(g_starter_templates[i], i, 1);
    }
    if (!ok)
        rs_log("OrbiSkate: starter_loadout: templates not recognised, loadout left as is");
    __sync_synchronize();
    g_starter_state = ok ? 2 : 3;
}

static void unlock_neighborhood_boundary(uint64_t vm, uint32_t pc) {
#if defined(HASH_EXPR_NEIGHBORHOOD_UNLOCK)
    // Runs for every expression on every thread: no syscall before the key test (readable() here stuttered the game).
    // The key read is the same as starter_from_expression's, a field the VM itself reads next.
    static int on = -1;
    if (on < 0)
        on = cfg_enabled("unlock_neighborhoods");
    if (pc || !on)
        return;
    uint64_t current = *(const volatile uint64_t *)(vm + ADDR_VM_RESOURCE);
    if (!current || *(const volatile uint32_t *)(current + ADDR_EXPRESSION_KEY) != HASH_EXPR_NEIGHBORHOOD_UNLOCK)
        return;

    uint32_t r14d = stall_u32(current + 0x20);
    r14d = (r14d + 0xf) & ~0xf;
    uint64_t registers = r14d + stall_u64(vm + 0x30);
    static volatile int s_hits;
    int hit = __sync_fetch_and_add(&s_hits, 1);
    if (readable(registers + 0x20, 16, NULL, NULL)) {
        if (hit < 6)
            rs_log("OrbiSkate: [+%lu ms] neighborhood_expr hit %d: vm 0x%lx regs 0x%lx r20=0x%x r28=0x%x",
                   elapsed_ms(), hit, (unsigned long)vm, (unsigned long)registers,
                   stall_u32(registers + 0x20), stall_u32(registers + 0x28));
        *(volatile uint32_t *)(registers + 0x28) = 1;
    } else if (hit < 6) {
        rs_log("OrbiSkate: neighborhood_expr hit %d: registers 0x%lx unreadable", hit, (unsigned long)registers);
    }
#endif
}

// local_triggers=1: ReSkate local_entitlement_trigger_runtime. The two EntitlementTrigger graphs (bus stops) need
// "connected" and "profile_save ready" (hash 0x65e228bd); offline both are false and the graphs stay idle. While one of
// these two exact graphs runs, the two Flow natives answer true; everything else gets the native answer. On PS4 the
// natives' adapters inline the test, so their pointers in the native records are replaced (data, checked first).
// The running expression is found per thread: execute_expression records its VM under the thread pointer (fs:0).
// notes/re/progression_entitlement_triggers.md
#define RS_EXPR_SLOTS 128
static struct {
    volatile uint64_t thread, vm;
} g_running_expression[RS_EXPR_SLOTS];
static volatile int g_track_expressions;

static uint64_t thread_pointer(void) {
    uint64_t t;
    __asm__ volatile("mov %%fs:0, %0" : "=r"(t));
    return t;
}

// Slot of the calling thread (claimed on first use), NULL if the table is full.
static volatile uint64_t *expression_slot(void) {
    uint64_t t = thread_pointer();
    for (uint32_t i = 0, h = (uint32_t)(t >> 6); i < RS_EXPR_SLOTS; i++) {
        uint32_t s = (h + i) % RS_EXPR_SLOTS;
        if (g_running_expression[s].thread == t ||
            (!g_running_expression[s].thread && __sync_bool_compare_and_swap(&g_running_expression[s].thread, 0, t)))
            return &g_running_expression[s].vm;
    }
    return NULL;
}

#if defined(ADDR_NATIVE_CONNECTED_A)
static const struct {
    uint32_t key, layout[10];
} RS_TRIGGER_GRAPHS[] = {
    {0xe988e00a, {176, 2136, 718, 2441, 12, 0, 25, 1638575, 4063243, 16845056}}, // EntitlementTrigger.Activate
    {0xb8fdb421, {176, 2136, 718, 2440, 12, 0, 25, 1966254, 4063254, 16845056}}, // EntitlementTrigger.OnEntitlementsChanged
};
#define RS_PROFILE_SAVE_HASH 0x65e228bdu

static int in_trigger_graph(int gate) {
    volatile uint64_t *slot = expression_slot();
    uint64_t vm = slot ? *slot : 0;
    if (!vm)
        return 0;
    uint64_t resource = *(const volatile uint64_t *)(vm + ADDR_VM_RESOURCE);
    if (!resource)
        return 0;
    uint32_t key = *(const volatile uint32_t *)(resource + ADDR_EXPRESSION_KEY);
    for (size_t i = 0; i < sizeof(RS_TRIGGER_GRAPHS) / sizeof(RS_TRIGGER_GRAPHS[0]); i++) {
        if (key != RS_TRIGGER_GRAPHS[i].key || stall_u64(stall_u64(vm + ADDR_VM_INSTANCE)) != resource ||
            !readable(resource + ADDR_EXPRESSION_LAYOUT, 40, NULL, NULL) ||
            memcmp((const void *)(resource + ADDR_EXPRESSION_LAYOUT), RS_TRIGGER_GRAPHS[i].layout, 40) != 0)
            continue;
        static volatile uint32_t logged;
        uint32_t bit = 1u << (i * 2 + gate);
        if (!(__sync_fetch_and_or(&logged, bit) & bit))
            rs_log("OrbiSkate: [+%lu ms] triggers: %s answered ready for %s", elapsed_ms(), gate ? "save service" : "connection",
                   i ? "EntitlementTrigger.OnEntitlementsChanged" : "EntitlementTrigger.Activate");
        return 1;
    }
    return 0;
}

typedef uint8_t (*connected_a_fn)(uint64_t, uint8_t **);
typedef uint8_t (*connected_b_fn)(uint8_t *);
typedef uint8_t (*save_ready_a_fn)(uint64_t, uint8_t **, const int32_t **);
typedef uint8_t (*save_ready_b_fn)(const int32_t *, uint8_t *);

static uint8_t connected_a(uint64_t ctx, uint8_t **out) {
    if (in_trigger_graph(0))
        return **out = 1;
    return ((connected_a_fn)(g_base + ADDR_NATIVE_CONNECTED_A_FN))(ctx, out);
}

static uint8_t connected_b(uint8_t *out) {
    if (in_trigger_graph(0))
        return *out = 1;
    return ((connected_b_fn)(g_base + ADDR_NATIVE_CONNECTED_B_FN))(out);
}

static uint8_t save_ready_a(uint64_t ctx, uint8_t **out, const int32_t **hash) {
    if ((uint32_t)**hash == RS_PROFILE_SAVE_HASH && in_trigger_graph(1))
        return **out = 1;
    return ((save_ready_a_fn)(g_base + ADDR_NATIVE_SAVE_READY_A_FN))(ctx, out, hash);
}

static uint8_t save_ready_b(const int32_t *hash, uint8_t *out) {
    if ((uint32_t)*hash == RS_PROFILE_SAVE_HASH && in_trigger_graph(1))
        return *out = 1;
    return ((save_ready_b_fn)(g_base + ADDR_NATIVE_SAVE_READY_B_FN))(hash, out);
}

// Needs the expression hooks (starter_loadout=1), which record the running VM.
static void patch_trigger_natives(void) {
    static const struct {
        uint64_t slot, expected;
        void *hook;
    } slots[4] = {{ADDR_NATIVE_CONNECTED_A, ADDR_NATIVE_CONNECTED_A_FN, (void *)connected_a},
                  {ADDR_NATIVE_CONNECTED_B, ADDR_NATIVE_CONNECTED_B_FN, (void *)connected_b},
                  {ADDR_NATIVE_SAVE_READY_A, ADDR_NATIVE_SAVE_READY_A_FN, (void *)save_ready_a},
                  {ADDR_NATIVE_SAVE_READY_B, ADDR_NATIVE_SAVE_READY_B_FN, (void *)save_ready_b}};
    if (!cfg_enabled("local_triggers") || !g_expr_hook_installed || !g_expr_profiled_hook_installed) {
        rs_log("OrbiSkate: local_triggers disabled (local_triggers=0 or expression hooks not installed)");
        return;
    }
    for (int i = 0; i < 4; i++) {
        uint64_t at = g_base + slots[i].slot;
        if (!readable(at, 8, NULL, NULL) || stall_u64(at) != g_base + slots[i].expected) {
            rs_log("OrbiSkate: local_triggers: native slot 0x%lx holds 0x%lx, expected 0x%lx: nothing patched",
                   (unsigned long)slots[i].slot, (unsigned long)(stall_u64(at) - g_base), (unsigned long)slots[i].expected);
            return;
        }
    }
    g_track_expressions = 1;
    __sync_synchronize();
    for (int i = 0; i < 4; i++)
        *(volatile uint64_t *)(g_base + slots[i].slot) = (uint64_t)slots[i].hook;
    rs_log("OrbiSkate: local_triggers: 4 native adapters replaced");
}
#else
static void patch_trigger_natives(void) { rs_log("OrbiSkate: local_triggers: no address for this game version"); }
#endif

static void execute_expression_hook(uint64_t vm, uint32_t pc) {
    starter_from_expression(vm, pc);
    unlock_neighborhood_boundary(vm, pc);
    trace_expression(vm, pc);
    volatile uint64_t *slot = g_track_expressions ? expression_slot() : NULL;
    uint64_t previous = slot ? *slot : 0;
    if (slot)
        *slot = vm;
    ((execute_expression_fn)g_expr_detour.StubPtr)(vm, pc);
    if (slot)
        *slot = previous;
}

static void execute_profiled_expression_hook(uint64_t vm, uint32_t pc, uint64_t profiler) {
    starter_from_expression(vm, pc);
    unlock_neighborhood_boundary(vm, pc);
    trace_expression(vm, pc);
    volatile uint64_t *slot = g_track_expressions ? expression_slot() : NULL;
    uint64_t previous = slot ? *slot : 0;
    if (slot)
        *slot = vm;
    ((execute_profiled_expression_fn)g_expr_profiled_detour.StubPtr)(vm, pc, profiler);
    if (slot)
        *slot = previous;
}

static void hook_expressions(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; push rax  (14 bytes, no RIP use)
    static const uint8_t plain[14] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50};
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0x18  (17 bytes, no RIP use)
    static const uint8_t profiled[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                         0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x18};
    const AddrSite *site = find_site("init_starter_loadout");
    if (cfg_enabled("starter_loadout") &&
        (!readable(g_base + site->offset, site->length, NULL, NULL) ||
         memcmp((const void *)(g_base + site->offset), site->bytes, site->length) != 0 ||
         stall_u32(g_base + ADDR_EMPTY_ARRAY - 4) != 0)) {
        rs_log("OrbiSkate: starter_loadout: rs_init_starter_loadout bytes or empty array MISMATCH, nothing hooked");
        return;
    }
    install_logging_hook("starter_loadout", "execute_expression", &g_expr_detour, (void *)execute_expression_hook, plain,
                         sizeof(plain), &g_expr_hook_installed);
    install_logging_hook("starter_loadout", "execute_profiled_expression", &g_expr_profiled_detour,
                         (void *)execute_profiled_expression_hook, profiled, sizeof(profiled), &g_expr_profiled_hook_installed);
}

// Game thread only. ReSkate's manager checks ([mgr] state 0, +0x198 model, +0x1b0 binding) are not verified on PS4: logged.
static void init_starter_loadout(void) {
    if (g_starter_state != 2)
        return;
    g_starter_state = 3;
    uint64_t mgr = stall_u64(g_base + ADDR_LOADOUT_MANAGER), arr = stall_u64(mgr + ADDR_LOADOUT_ARRAY);
    uint64_t count = arr == ~0ull ? ~0ull : stall_u32(arr - 4) & 0x7fffffff;
    rs_log("OrbiSkate: [+%lu ms] starter_loadout: manager 0x%lx, [mgr] 0x%lx, +0x198 0x%lx, +0x1b0 0x%lx, loadout count %lu",
           elapsed_ms(), (unsigned long)mgr, (unsigned long)stall_u32(mgr), (unsigned long)stall_u64(mgr + 0x198),
           (unsigned long)stall_u64(mgr + 0x1b0), (unsigned long)count);
    if (!mgr || mgr == ~0ull || count != 0) {
        rs_log("OrbiSkate: starter_loadout: no manager or loadout already set, nothing called");
        return;
    }
    for (int i = 0; i < 3; i++)
        if (!starter_template_ok(g_starter_templates[i], i, 0)) {
            rs_log("OrbiSkate: starter_loadout: template %d changed since recorded, nothing called", i);
            return;
        }
    // Engine array: capacity at p-8, count at p-4, then 16-byte {template, presets} entries. No preset: the empty array.
    static struct {
        uint32_t capacity, count;
        uint64_t entries[6];
    } definitions;
    definitions.capacity = definitions.count = 3;
    for (int i = 0; i < 3; i++) {
        definitions.entries[2 * i] = g_starter_templates[i];
        definitions.entries[2 * i + 1] = g_base + ADDR_EMPTY_ARRAY;
    }
    const uint64_t list = (uint64_t)definitions.entries, no_preset = 0;
    ((init_starter_loadout_fn)(g_base + find_site("init_starter_loadout")->offset))(0, &list, &no_preset);
    arr = stall_u64(mgr + ADDR_LOADOUT_ARRAY);
    rs_log("OrbiSkate: [+%lu ms] starter_loadout: rs_init_starter_loadout called, loadout count now %lu", elapsed_ms(),
           (unsigned long)(arr == ~0ull ? ~0ull : stall_u32(arr - 4) & 0x7fffffff));
}

typedef void (*skater_slot_resize_fn)(uint64_t, uint32_t);
typedef void (*skater_slot_select_fn)(uint64_t, uint32_t);
typedef int32_t (*skater_slot_selected_fn)(uint64_t);

static void maintain_skater_slots(void) {
#if defined(ADDR_SKATER_SLOT_RESIZE) && defined(ADDR_SKATER_SLOT_SELECT) && defined(ADDR_LOADOUT_SETTINGS_PTR)
    // Disabled path: ADDR_SKATER_SLOT_SELECTED (0x1b70ded) is not a real function entry and the
    // resize/select sequence crashed the game right after boot. Only runs if explicitly enabled.
    if (!cfg_enabled("unlock_slots"))
        return;

    uint64_t settings = stall_u64(g_base + ADDR_LOADOUT_SETTINGS_PTR);
    if (settings && settings != ~0ull && readable(settings, 0x60, NULL, NULL)) {
        *(volatile uint32_t *)(settings + 0x48) = 10; // MinSkaterLoadoutCount
        *(volatile uint32_t *)(settings + 0x4c) = 10; // MaxSkaterLoadoutCount
        *(volatile uint8_t *)(settings + 0x53) = 1;  // ForceOwnMaxSlots
    }

    uint64_t mgr = stall_u64(g_base + ADDR_LOADOUT_MANAGER);
    if (!mgr || mgr == ~0ull || !readable(mgr, 0x1b8, NULL, NULL))
        return;
    uint64_t model = stall_u64(mgr + 0x198);
    uint64_t slots = stall_u64(mgr + 0x1a8);
    if (!model || !slots || model == ~0ull || slots == ~0ull)
        return;

    uint32_t count = stall_u32(mgr + 0x150);
    static int s_logged_slots = 0;
    if (count < 10) {
        ((skater_slot_resize_fn)(g_base + ADDR_SKATER_SLOT_RESIZE))(mgr, 10);
        rs_log("OrbiSkate: [+%lu ms] skater_slots: resized manager 0x%lx slots from %u to 10",
               elapsed_ms(), (unsigned long)mgr, count);
    }

    int32_t selected = -1;
#if defined(ADDR_SKATER_SLOT_SELECTED)
    selected = ((skater_slot_selected_fn)(g_base + ADDR_SKATER_SLOT_SELECTED))(mgr);
#endif
    if (selected == -1) {
        ((skater_slot_select_fn)(g_base + ADDR_SKATER_SLOT_SELECT))(mgr, 0);
        rs_log("OrbiSkate: [+%lu ms] skater_slots: selected slot 0 on manager 0x%lx",
               elapsed_ms(), (unsigned long)mgr);
    } else if (!s_logged_slots) {
        s_logged_slots = 1;
        rs_log("OrbiSkate: [+%lu ms] skater_slots: active, count %u, selected slot %d",
               elapsed_ms(), stall_u32(mgr + 0x150), selected);
    }
#endif
}

static void unlock_neighborhood_record(void *source) {
    if (!source || !readable((uint64_t)source, 0xc0, NULL, NULL))
        return;
    static const uint16_t str_offsets[] = {0x88, 0x80, 0x30, 0x20};
    int is_district = 0;
    for (int i = 0; i < 4; i++) {
        uint64_t p = 0;
        if (read_u64((uint64_t)source + str_offsets[i], &p) && p > 0x10000 && readable(p, 8, NULL, NULL)) {
            char name[64] = {0};
            read_cstr(p, name, sizeof(name));
            if (strstr(name, "neighbourhood") || strstr(name, "entertainment") ||
                strstr(name, "financial") || strstr(name, "historic") || strstr(name, "stadium")) {
                is_district = 1;
                break;
            }
        }
    }
    if (is_district) {
        static volatile int s_district_logs;
        if (__sync_fetch_and_add(&s_district_logs, 1) < 8)
            rs_log("OrbiSkate: [+%lu ms] neighborhoods: district record 0x%lx unlocked=%u rank=%u", elapsed_ms(),
                   (unsigned long)source, stall_u8((uint64_t)source + 0xbd), stall_u32((uint64_t)source + 0x74));
        *(volatile uint8_t *)((uintptr_t)source + 0xbd) = 1; // unlocked
        *(volatile uint8_t *)((uintptr_t)source + 0xbc) = 1;
        *(volatile uint8_t *)((uintptr_t)source + 0x3c) = 1;
        *(volatile uint32_t *)((uintptr_t)source + 0x74) = 10; // max rank
        *(volatile uint32_t *)((uintptr_t)source + 0x68) = 10; // max xp rank
        *(volatile uint8_t *)((uintptr_t)source + 0x78) = 1;  // at_max
    }
}

static Detour g_publish_detour;
static volatile int g_publish_hook_installed;
typedef uint8_t (*models_publish_fn)(uint64_t, uint32_t, uint64_t, void *);

#if defined(ADDR_MODEL_PUBLISH)
static uint8_t models_publish_hook(uint64_t model, uint32_t context, uint64_t type, void *source) {
    // Only neighborhood records: readable() is a syscall, and the game publishes UI models all the time.
    if (type == g_base + ADDR_NEIGHBORHOOD_RECORD_TYPE && cfg_enabled("unlock_neighborhoods"))
        unlock_neighborhood_record(source);
    return ((models_publish_fn)g_publish_detour.StubPtr)(model, context, type, source);
}
#endif

static void hook_models_publish(void) {
#if defined(ADDR_MODEL_PUBLISH)
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x38, 0x01, 0x00, 0x00};
    install_logging_hook("unlock_neighborhoods", "models_publish", &g_publish_detour,
                         (void *)models_publish_hook, displaced, sizeof(displaced),
                         &g_publish_hook_installed);
#endif
}

typedef uint64_t (*get_model_fn)(uint32_t);
static void unlock_active_neighborhoods(void) {
#if defined(ADDR_MODEL_GET) && defined(HASH_MODEL_DATABASE)
    // One full scan once the database is ready: models_publish_hook covers records published later. Scanning on every
    // tick lags the game. Game thread only, so a plain flag is enough.
    static int s_done;
    if (s_done || !cfg_enabled("unlock_neighborhoods"))
        return;
    get_model_fn get_fn = (get_model_fn)(g_base + ADDR_MODEL_GET);
    uint64_t model = get_fn(HASH_MODEL_DATABASE);
    static int s_logged_model, s_model_ticks;
    if (!s_logged_model && ++s_model_ticks > 40) { // calls, one per RS_TICK_MAINTENANCE_PERIOD ticks
        s_logged_model = 1;
        rs_log("OrbiSkate: [+%lu ms] neighborhoods: model 0x%lx buckets 0x%lx count %u", elapsed_ms(),
               (unsigned long)model, (unsigned long)(model && model != ~0ull ? stall_u64(model + 0x80) : 0),
               model && model != ~0ull ? stall_u32(model + 0x88) : 0);
    }
    if (!model || model == ~0ull || !readable(model, 0x90, NULL, NULL))
        return;
    uint64_t buckets = stall_u64(model + 0x80);
    uint32_t bucket_count = stall_u32(model + 0x88);
    if (!buckets || buckets == ~0ull || bucket_count == 0 || bucket_count > 0x100000)
        return;
    if (!readable(buckets, (size_t)bucket_count * 8, NULL, NULL))
        return;

    int unlocked_count = 0;
    for (uint32_t b = 0; b < bucket_count; b++) {
        uint64_t node = stall_u64(buckets + b * 8);
        while (node && node != ~0ull && readable(node, 0x18, NULL, NULL)) {
            uint64_t rec = stall_u64(node + 8);
            if (rec && rec != ~0ull) {
                if (readable(rec, 0xc0, NULL, NULL)) {
                    uint8_t prior = stall_u8(rec + 0xbd);
                    unlock_neighborhood_record((void *)rec);
                    if (prior == 0 && stall_u8(rec + 0xbd) == 1)
                        unlocked_count++;
                }
            }
            node = stall_u64(node + 0x10);
        }
    }
    s_done = 1;
    rs_log("OrbiSkate: [+%lu ms] neighborhoods: one-time scan of %u buckets done, %d district records unlocked",
           elapsed_ms(), bucket_count, unlocked_count);
#endif
}


// log_event_send=1: read-only log of the play events the game sends (ReSkate's send_event_hook records them locally
// instead; on PS4 offline they go to the progression service). Logs each id at its 1st, 2nd, 10th, 100th, 1000th send,
// then calls the original unchanged. notes/re/progression_service_guard.md
typedef void (*play_event_send_fn)(uint64_t, const char *const *, const char *const *); // (sys, id, context) since 1.30
static Detour g_send_detour;
static volatile int g_send_hook_installed;
static struct {
    char id[96];
    uint32_t count;
} g_sent[64];
static volatile int g_sent_lock;

static void play_event_send_hook(uint64_t sys, const char *const *wrapper, const char *const *context) {
    char id[96], ctx[64];
    read_cstr(wrapper ? (uint64_t)*wrapper : 0, id, sizeof(id));
#if defined(PS4_VERSION_130)
    read_cstr(context ? (uint64_t)*context : 0, ctx, sizeof(ctx));
#else
    ctx[0] = 0; // 1.25/1.29 take (sys, id): rdx is not an argument, forwarded untouched
#endif
    uint32_t count = 0;
    while (__sync_lock_test_and_set(&g_sent_lock, 1))
        ;
    for (int i = 0; i < 64; i++)
        if (!g_sent[i].id[0] || strcmp(g_sent[i].id, id) == 0) {
            if (!g_sent[i].id[0])
                strcpy(g_sent[i].id, id);
            count = ++g_sent[i].count;
            break;
        }
    __sync_lock_release(&g_sent_lock);
    if (count == 1 || count == 2 || count == 10 || count == 100 || count == 1000)
        rs_log("OrbiSkate: [+%lu ms] play event send #%u '%s' context '%s' (system 0x%lx, present %lu) from Ghidra 0x%lx",
               elapsed_ms(), count, id, ctx, (unsigned long)sys, (unsigned long)stall_u8(sys + ADDR_PLAY_EVENTS_PRESENT),
               (unsigned long)ghidra((uint64_t)__builtin_return_address(0)));
    if (cfg_enabled("save_db"))
        save_db_record_play_event(id);
    ((play_event_send_fn)g_send_detour.StubPtr)(sys, wrapper, context);
}

static void hook_play_event_send(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0x118 (1.25) / 0x138 (1.29) /
    // 0x128 (1.30)  (20 bytes, no RIP use)
#if defined(PS4_VERSION_125)
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x18, 0x01, 0x00, 0x00};
#elif defined(PS4_VERSION_130)
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x28, 0x01, 0x00, 0x00};
#else
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x38, 0x01, 0x00, 0x00};
#endif
    install_logging_hook("log_event_send", "play_event_send", &g_send_detour, (void *)play_event_send_hook, displaced,
                         sizeof(displaced), &g_send_hook_installed);
}

#if defined(ADDR_USER_VALUE_TYPE) // 1.29 only
// local_user_values=1: ReSkate local_user_settings (user_get_* / user_set_*), persistence part. The game already keeps
// each save service's values in memory offline (pending/confirmed maps read by rs_user_value_get), so on PS4 the
// getters stay native: the shared setter hook records every scalar value in the save database, and the client tick
// writes the saved values back once per service through the game's typed setters. notes/re/profile_user_values.md
static const char *const RS_USER_SERVICES[SAVE_DB_USER_SERVICES] = {"save_service_profile_settings", "save_service_profile",
                                                                   "save_service_audio"};
static volatile uint64_t g_user_services[SAVE_DB_USER_SERVICES]; // user value service of each save service, 0 unknown
typedef uint64_t (*user_value_save_fn)(uint64_t, const char *const *, const uint64_t *, const void *);
static Detour g_user_save_detour;
static volatile int g_user_save_hook_installed;

static void record_user_value(uint64_t service, const char *const *key, const uint64_t *value) {
    static volatile uint32_t logged;
    SaveDbUserValue v;
    memset(&v, 0, sizeof(v));
    v.service = -1;
    for (int i = 0; i < SAVE_DB_USER_SERVICES; i++)
        if (service && g_user_services[i] == service)
            v.service = i;
    uint64_t key_text = 0, obj = 0;
    if (!read_u64((uintptr_t)key, &key_text) || !read_u64((uintptr_t)value, &obj) ||
        !readable(obj + ADDR_USER_VALUE_TYPE, 0x18, NULL, NULL))
        return;
    read_cstr(key_text, v.key, sizeof(v.key));
    v.type = (int32_t)stall_u32(obj + ADDR_USER_VALUE_TYPE);
    uint64_t payload = obj + ADDR_USER_VALUE_PAYLOAD;
    if (v.type == 1)
        read_cstr(stall_u8(payload + 0xf) & 0x80 ? stall_u64(payload) : payload, v.text, sizeof(v.text));
    else if (v.type == 2)
        v.integer = (int64_t)stall_u64(payload);
    else if (v.type == 3)
        memcpy(&v.number, (const void *)payload, sizeof(v.number));
    else if (v.type == 4)
        v.integer = stall_u8(payload) != 0;
    int kept = v.service >= 0 && save_db_record_user_value(&v);
    if (__sync_add_and_fetch(&logged, 1) <= 40)
        rs_log("OrbiSkate: [+%lu ms] user value '%s' type %d service %d (0x%lx): %s", elapsed_ms(), v.key, (int)v.type,
               (int)v.service, (unsigned long)service, kept ? "saved" : "not saved");
}

static uint64_t user_value_save_hook(uint64_t service, const char *const *key, const uint64_t *value, const void *callback) {
    if (cfg_enabled("save_db"))
        record_user_value(service, key, value);
    return ((user_value_save_fn)g_user_save_detour.StubPtr)(service, key, value, callback);
}

static void hook_user_value_save(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0x68  (17 bytes, no RIP use)
    static const uint8_t displaced[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                          0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x68};
    install_logging_hook("local_user_values", "user_value_save", &g_user_save_detour, (void *)user_value_save_hook,
                         displaced, sizeof(displaced), &g_user_save_hook_installed);
}

// Game thread (client tick). Finds the three user value services, then gives each one its saved values once, through
// the typed setters (rs_user_set_*), with an empty callback: the game stores them in its pending map as if the player
// had just set them, and the save hook sees them unchanged.
static void hydrate_user_values(void) {
    typedef uint64_t (*lookup_fn)(uint64_t);
    typedef void (*set_text_fn)(uint64_t, const char *const *, const char *, const void *);
    typedef void (*set_integer_fn)(uint64_t, const char *const *, int64_t, const void *);
    typedef void (*set_number_fn)(uint64_t, const char *const *, const void *, double);
    typedef void (*set_bool_fn)(uint64_t, const char *const *, int, const void *);
    static int state; // 0 unchecked, 1 functions verified, -1 refused
    static uint64_t lookup[SAVE_DB_USER_SERVICES], set_text, set_integer, set_number, set_bool;
    static uint64_t done[SAVE_DB_USER_SERVICES];
    static SaveDbUserValue values[SAVE_DB_MAX_USER_VALUES];
    if (!g_user_save_hook_installed || state < 0)
        return;
    if (state == 0) {
        for (int i = 0; i < SAVE_DB_USER_SERVICES; i++)
            lookup[i] = checked_function(RS_USER_SERVICES[i]);
        set_text = checked_function("user_set_string");
        set_integer = checked_function("user_set_integer");
        set_number = checked_function("user_set_number");
        set_bool = checked_function("user_set_bool");
        state = lookup[0] && lookup[1] && lookup[2] && set_text && set_integer && set_number && set_bool ? 1 : -1;
        if (state < 0) {
            rs_log("OrbiSkate: local_user_values: saved values are not loaded into the game");
            return;
        }
    }
    uint64_t backend = 0;
    if (!read_u64(g_base + ADDR_ENGINE_BACKEND_SERVICES, &backend) || !backend)
        return;
    int n = -2;
    for (int s = 0; s < SAVE_DB_USER_SERVICES; s++) {
        uint64_t save = ((lookup_fn)lookup[s])(backend);
        uint64_t service = save ? save + ADDR_SAVE_SERVICE_USER_VALUES : 0;
        g_user_services[s] = service;
        if (!service || done[s] == service)
            continue;
        if (n == -2)
            n = save_db_user_values(values, SAVE_DB_MAX_USER_VALUES);
        if (n < 0)
            return; // save thread still loading
        uint64_t callback[8] = {0}; // std::function manager (+0x30) null: no callback
        int count = 0;
        for (int i = 0; i < n; i++) {
            const SaveDbUserValue *v = &values[i];
            // 'options' bools (service 0) also go to profile_save, where the profile options are read (get_bool
            // 0x25c71a0); ReSkate's own "ReSkate.*" options are not game keys.
            if ((v->service != s && !(s == 1 && v->service == 0 && v->type == 4)) || strncmp(v->key, "ReSkate.", 8) == 0)
                continue;
            const char *key = v->key;
            if (v->type == 1)
                ((set_text_fn)set_text)(service, &key, v->text, callback);
            else if (v->type == 2)
                ((set_integer_fn)set_integer)(service, &key, v->integer, callback);
            else if (v->type == 3)
                ((set_number_fn)set_number)(service, &key, callback, v->number);
            else
                ((set_bool_fn)set_bool)(service, &key, v->integer != 0, callback);
            count++;
        }
        done[s] = service;
        rs_log("OrbiSkate: [+%lu ms] local_user_values: %s service 0x%lx, %d saved value(s) loaded", elapsed_ms(),
               RS_USER_SERVICES[s], (unsigned long)service, count);
    }
}
#else
static void hook_user_value_save(void) { rs_log("OrbiSkate: local_user_values: no address for this game version"); }
static void hydrate_user_values(void) {}
#endif

#if defined(ADDR_RECIPE_TEMPLATE_KEY) // 1.29 only
// local_loadouts=1: ReSkate load_cosmetic_hook / save_cosmetic_hook (Extension/Customization/local_customization_runtime.cpp)
// without the catalog checks and the held slots. Saving stores the preset in cosmetic_loadouts and runs the game's own
// success callback (copies the outfit to the record's baseline) instead of sending it to the character service. Loading
// fills the game's default recipes, slot by slot, with the saved items through the game's recipe copy.
// Both call game functions from inside the hook, on the game's calling thread (user-approved exception, as ReSkate).
// notes/re/profile_cosmetic_loadouts.md
#define RS_CARD_TEMPLATE 2169419386u // RIP Card recipe: never a skater preset (ReSkate card_is_not_skater_preset)
typedef uint8_t (*load_cosmetic_fn)(const char *const *, uint64_t *);
typedef void (*save_cosmetic_fn)(uint64_t, uint64_t *, const char *, const char *, int);
typedef void (*save_done_fn)(const uint64_t *, uint64_t *, uint64_t *);
typedef void (*recipe_assign_fn)(uint64_t, const void *);
static Detour g_load_cosmetic_detour, g_save_cosmetic_detour;
static volatile int g_load_cosmetic_installed, g_save_cosmetic_installed;
static uint64_t g_save_done, g_recipe_assign; // checked once at install
static uint32_t g_loadout_blob[SAVE_DB_MAX_LOADOUT_WORDS];
static volatile int g_loadout_lock;
// Presets whose saved outfit could not be loaded: never overwritten this session (ReSkate blocked_loadouts).
static char g_blocked_loadouts[SAVE_DB_MAX_LOADOUTS][64];

static uint32_t cosmetic_hash(const char *s) {
    if (!*s)
        return 0;
    uint32_t h = 5381;
    for (; *s; s++)
        h = h * 33 ^ (unsigned char)*s;
    return h;
}

static int loadout_blocked(const char *id, int add) {
    for (int i = 0; i < SAVE_DB_MAX_LOADOUTS; i++) {
        if (strcmp(g_blocked_loadouts[i], id) == 0)
            return 1;
        if (add && !g_blocked_loadouts[i][0] && strlen(id) < sizeof(g_blocked_loadouts[i])) {
            strcpy(g_blocked_loadouts[i], id);
            return 1;
        }
    }
    return 0;
}

// vector<Recipe> at `vec` -> blob (save_db.h layout) in g_loadout_blob. Returns the word count, 0 if refused.
static uint32_t read_native_recipes(uint64_t vec, const char **why) {
    uint64_t begin = 0, end = 0;
    if (!read_u64(vec, &begin) || !read_u64(vec + 8, &end) || !begin || end <= begin || (end - begin) % 0x28 ||
        (end - begin) / 0x28 > SAVE_DB_MAX_LOADOUT_RECIPES || !readable(begin, end - begin, NULL, NULL)) {
        *why = "invalid recipe vector";
        return 0;
    }
    uint32_t *b = g_loadout_blob, p = 0, cap = SAVE_DB_MAX_LOADOUT_WORDS;
    b[p++] = (uint32_t)((end - begin) / 0x28);
    for (uint64_t r = begin; r < end; r += 0x28) {
        uint64_t res = stall_u64(r), scalars = stall_u64(r + 8), items = stall_u64(r + 0x10);
        int64_t ns = native_count(scalars, 4, 512), ni = native_count(items, 0x18, 256);
        if (!readable(res + ADDR_RECIPE_TEMPLATE_KEY, 8, NULL, NULL) || ns < 0 || ni < 0 || p + 4 + ns > cap) {
            *why = "unreadable recipe";
            return 0;
        }
        b[p++] = stall_u32(res + ADDR_RECIPE_TEMPLATE_KEY);
        b[p++] = stall_u32(res + ADDR_RECIPE_TEMPLATE_KEY + 4);
        b[p++] = (uint32_t)ns;
        memcpy(b + p, (const void *)scalars, (size_t)ns * 4);
        p += (uint32_t)ns;
        b[p++] = (uint32_t)ni;
        for (int64_t i = 0; i < ni; i++) {
            uint64_t item = items + (uint64_t)i * 0x18, params = stall_u64(item + 8);
            uint32_t hash = stall_u32(item + 0x10);
            char asset[256];
            read_cstr(stall_u64(item), asset, sizeof(asset));
            int64_t np = native_count(params, 4, 128);
            uint32_t asset_words = (uint32_t)(strlen(asset) + 4) / 4;
            if (np < 0 || hash != cosmetic_hash(asset) || p + 4 + asset_words + np > cap) {
                *why = hash && !asset[0] ? "item without asset name (catalog lookup not ported)" : "unreadable item";
                return 0;
            }
            b[p++] = stall_u32(item + 0x14);
            b[p++] = hash;
            b[p++] = asset_words;
            memset(b + p, 0, asset_words * 4u);
            memcpy(b + p, asset, strlen(asset));
            p += asset_words;
            b[p++] = (uint32_t)np;
            memcpy(b + p, (const void *)params, (size_t)np * 4);
            p += (uint32_t)np;
        }
    }
    if (b[0] == 1 && b[1] == RS_CARD_TEMPLATE) {
        *why = "RIP Card is not a skater preset";
        return 0;
    }
    return p;
}

static void save_cosmetic_hook(uint64_t manager, uint64_t *record, const char *id, const char *reason, int changed_only) {
    char name[64];
    read_cstr((uint64_t)id, name, sizeof(name));
    const char *why = NULL;
    while (__sync_lock_test_and_set(&g_loadout_lock, 1))
        ;
    uint32_t words = name[0] && !loadout_blocked(name, 0) ? read_native_recipes((uint64_t)record, &why) : 0;
    int saved = words && save_db_record_loadout(name, g_loadout_blob, words);
    __sync_lock_release(&g_loadout_lock);
    rs_log("OrbiSkate: [+%lu ms] loadouts: save '%s' (%u words): %s", elapsed_ms(), name, words,
           saved ? "saved" : why ? why : loadout_blocked(name, 0) ? "blocked (its saved outfit did not load)" : "not saved");
    if (!saved) {
        if (!loadout_blocked(name, 0))
            ((save_cosmetic_fn)g_save_cosmetic_detour.StubPtr)(manager, record, id, reason, changed_only);
        return;
    }
    // As the character service's success: the callback copies the record to its baseline (record +0x20).
    uint64_t functor[2] = {0, (uint64_t)record};
    uint64_t error[5] = {g_base + ADDR_EMPTY_STRING, 0, 0, 0, 0}; // code u32 +0x20 = 0
    uint64_t response[2] = {0, 0};
    ((save_done_fn)g_save_done)(functor, error, response);
}

// Bump allocator for the borrowed arrays handed to the game's copy (it copies them into its own memory).
typedef struct {
    uint8_t *base;
    size_t used, cap;
} Arena;

static void *arena_array(Arena *a, uint32_t count, uint32_t elem) {
    size_t at = (a->used + 7) & ~(size_t)7, size = 8 + (size_t)count * elem;
    if (at + size > a->cap)
        return NULL;
    a->used = at + size;
    uint32_t *head = (uint32_t *)(a->base + at);
    head[0] = head[1] = count; // count read at element pointer -4
    return head + 2;
}

// Blob item at q: slot, hash, asset_words, asset..., param_count, params... Returns the next index, 0 if out of bounds.
static uint32_t next_item(const uint32_t *b, uint32_t q, uint32_t n) {
    if (q + 3 > n || q + 3 + b[q + 2] >= n)
        return 0;
    uint32_t next = q + 4 + b[q + 2] + b[q + 3 + b[q + 2]];
    return next <= n ? next : 0;
}

static int apply_loadout(const uint32_t *b, uint32_t n, uint64_t dest, const char **why) {
    uint64_t begin = 0, end = 0;
    if (!read_u64(dest, &begin) || !read_u64(dest + 8, &end) || !begin || end <= begin || (end - begin) % 0x28 ||
        !readable(begin, end - begin, NULL, NULL) || (end - begin) / 0x28 != b[0]) {
        *why = "recipe count differs from the game's";
        return 0;
    }
    Arena a = {malloc(1u << 20), 0, 1u << 20}; // ponytail: fixed 1 MiB, raise if "arena full" is logged
    struct {
        void *scalars, *items;
        uint64_t mask;
        uint32_t word;
        uint8_t flag, pad[3];
    } bodies[SAVE_DB_MAX_LOADOUT_RECIPES];
    uint32_t p = 1, recipes = b[0];
    *why = a.base ? NULL : "out of memory";
    for (uint32_t r = 0; !*why && r < recipes; r++) {
        uint64_t rec = begin + r * 0x28ull, res = stall_u64(rec), items = stall_u64(rec + 0x10);
        int64_t ns = native_count(stall_u64(rec + 8), 4, 512), ni = native_count(items, 0x18, 256);
        if (p + 3 > n || ns < 0 || ni < 0 || !readable(res + ADDR_RECIPE_TEMPLATE_KEY, 8, NULL, NULL) ||
            b[p] != stall_u32(res + ADDR_RECIPE_TEMPLATE_KEY) || b[p + 1] != stall_u32(res + ADDR_RECIPE_TEMPLATE_KEY + 4) ||
            b[p + 2] != (uint32_t)ns || p + 3 + ns >= n) {
            *why = "recipe template differs from the game's";
            break;
        }
        uint32_t *scalars = arena_array(&a, (uint32_t)ns, 4);
        if (scalars)
            memcpy(scalars, b + p + 3, (size_t)ns * 4);
        p += 3 + (uint32_t)ns;
        uint32_t saved_items = b[p++], first_item = p;
        for (uint32_t i = 0; p && i < saved_items; i++)
            p = next_item(b, p, n);
        if (!p) {
            *why = "malformed saved outfit";
            break;
        }
        uint64_t *out = arena_array(&a, (uint32_t)ni, 0x18);
        for (int64_t j = 0; out && scalars && j < ni; j++) {
            uint64_t def = items + (uint64_t)j * 0x18;
            uint32_t slot = stall_u32(def + 0x14);
            const uint32_t *match = NULL;
            for (uint32_t i = 0, q = first_item; i < saved_items; i++, q = next_item(b, q, n))
                if (b[q] == slot)
                    match = b + q;
            // Copies of the default item too: the game must never copy a string or array onto itself.
            char asset[256];
            const uint32_t *params;
            uint32_t np, hash;
            int64_t def_np = native_count(stall_u64(def + 8), 4, 128);
            if (match) {
                strcpy(asset, (const char *)(match + 3));
                hash = match[1];
                np = match[3 + match[2]];
                params = match + 4 + match[2];
            } else {
                read_cstr(stall_u64(def), asset, sizeof(asset));
                hash = stall_u32(def + 0x10);
                np = def_np < 0 ? 0 : (uint32_t)def_np;
                params = (const uint32_t *)stall_u64(def + 8);
            }
            char *text = arena_array(&a, (uint32_t)strlen(asset) + 1, 1);
            uint32_t *copy = arena_array(&a, np, 4);
            if (!text || !copy || (!match && def_np < 0)) {
                out = NULL;
                break;
            }
            strcpy(text, asset);
            if (np)
                memcpy(copy, params, (size_t)np * 4);
            out[j * 3] = (uint64_t)text;
            out[j * 3 + 1] = (uint64_t)copy;
            out[j * 3 + 2] = hash | (uint64_t)slot << 32;
        }
        if (!out || !scalars) {
            *why = "arena full or unreadable default item";
            break;
        }
        bodies[r].scalars = scalars;
        bodies[r].items = out;
        bodies[r].mask = stall_u64(rec + 0x18); // same array as the destination: the copy skips it
        bodies[r].word = stall_u32(rec + 0x20);
        bodies[r].flag = stall_u8(rec + 0x24);
    }
    if (!*why && p != n)
        *why = "malformed saved outfit";
    if (!*why)
        for (uint32_t r = 0; r < recipes; r++)
            ((recipe_assign_fn)g_recipe_assign)(begin + r * 0x28ull + 8, &bodies[r]);
    free(a.base);
    return !*why;
}

static uint8_t load_cosmetic_hook(const char *const *id, uint64_t *dest) {
    static uint32_t blob[SAVE_DB_MAX_LOADOUT_WORDS];
    char name[64] = "";
    if (id)
        read_cstr(stall_u64((uint64_t)id), name, sizeof(name));
    int n = name[0] ? save_db_loadout(name, blob, SAVE_DB_MAX_LOADOUT_WORDS) : 0;
    if (n <= 0)
        return ((load_cosmetic_fn)g_load_cosmetic_detour.StubPtr)(id, dest);
    const char *why = NULL;
    int ok = apply_loadout(blob, (uint32_t)n, (uint64_t)dest, &why);
    if (!ok)
        loadout_blocked(name, 1);
    rs_log("OrbiSkate: [+%lu ms] loadouts: load '%s' (%d words): %s", elapsed_ms(), name, n,
           ok ? "applied" : why ? why : "refused");
    return (uint8_t)ok;
}

static void hook_loadouts(void) {
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x108  (20 bytes, no RIP use), both functions
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x08, 0x01, 0x00, 0x00};
    if (!cfg_enabled("local_loadouts") || !cfg_enabled("save_db")) {
        rs_log("OrbiSkate: local_loadouts disabled (local_loadouts=0 or save_db=0)");
        return;
    }
    g_save_done = checked_function("save_cosmetic_done");
    g_recipe_assign = checked_function("recipe_body_assign");
    if (!g_save_done || !g_recipe_assign)
        return;
    install_logging_hook("local_loadouts", "save_cosmetic", &g_save_cosmetic_detour, (void *)save_cosmetic_hook, displaced,
                         sizeof(displaced), &g_save_cosmetic_installed);
    install_logging_hook("local_loadouts", "load_cosmetic", &g_load_cosmetic_detour, (void *)load_cosmetic_hook, displaced,
                         sizeof(displaced), &g_load_cosmetic_installed);
}
#else
static void hook_loadouts(void) { rs_log("OrbiSkate: local_loadouts: no address for this game version"); }
#endif

// Challenge begin/end requests (notes/re/progression_challenge_requests.md). log_challenges=1 logs every request.
// local_challenges=1 answers the requests for challenges of the local catalog as ReSkate's challenge_request: the hook
// returns a real request reference (rs_challenge_request_create) and keeps a copy of the VM callback; the client tick
// saves the attempt / receipt (save_db) and runs the callback with success, through the game's own invokers.
// Other ids go to the native request (and its "RealmAmpHub" / backend errors).
typedef uint64_t *(*challenge_request_fn)(uint64_t *, const char *const *, const char *const *, uint64_t, uint64_t);
typedef void (*delegate_manager_fn)(uint64_t *, const uint64_t *, int);
typedef void (*challenge_invoke_fn)(uint64_t *, uint64_t *);
typedef void (*request_create_fn)(uint64_t *, uint64_t);
typedef void (*error_construct_fn)(uint64_t *, uint32_t, const char *);
static Detour g_challenge_detour[2];
static volatile int g_challenge_hook_installed[2];

#define RS_MAX_PENDING_CHALLENGES 8
#define RS_MAX_CHALLENGE_PLAYERS 16
typedef struct {
    int ending;
    char id[64];
    uint64_t storage[2]; // end: {delegate, CString[] players}; begin: {delegate}
    int player_count, local_player, goal_count;
    char players[RS_MAX_CHALLENGE_PLAYERS][64];
    char goals[SAVE_DB_MAX_CHALLENGE_GOALS][64];
    const char *reject; // set when the request is invalid: answered with an error
} PendingChallenge;
static PendingChallenge g_pending_challenges[RS_MAX_PENDING_CHALLENGES];
static int g_pending_challenge_count;
static uint32_t g_challenge_attempts[64]; // attempt begun this session, by catalog slot (ReSkate r.attempts)
static char g_challenge_attempt_ids[64][64];

static int local_challenge(const char *id) {
    const SaveDbChallenge *list = NULL;
    int n = cfg_enabled("local_challenges") ? save_db_challenges(&list) : 0;
    for (int i = 0; i < n; i++)
        if (strcmp(list[i].id, id) == 0)
            return list[i].available;
    return 0;
}

static uint32_t *attempt_slot(const char *id, int create) {
    for (int i = 0; i < 64; i++)
        if (strcmp(g_challenge_attempt_ids[i], id) == 0)
            return &g_challenge_attempts[i];
    for (int i = 0; create && i < 64; i++)
        if (!g_challenge_attempt_ids[i][0]) {
            strcpy(g_challenge_attempt_ids[i], id);
            return &g_challenge_attempts[i];
        }
    return NULL;
}

// Array of CString at p (count at -4): copies up to max strings, -1 if unreadable or too many.
static int read_cstr_array(uint64_t p, char out[][64], int max, uint32_t stride) {
    int64_t n = native_count(p, stride, (uint32_t)max);
    for (int64_t i = 0; i < n; i++)
        read_cstr(stall_u64(p + (uint64_t)i * stride), out[i], 64);
    return (int)n;
}

static uint64_t *local_challenge_request(int ending, uint64_t *out, const char *id, const char *const *player,
                                         uint64_t values, uint64_t callback) {
    uint64_t manager = checked_function("challenge_delegate_manager"), create = checked_function("challenge_request_create");
    uint64_t backend = 0;
    if (!manager || !create || g_pending_challenge_count == RS_MAX_PENDING_CHALLENGES ||
        !read_u64(g_base + ADDR_ENGINE_BACKEND_SERVICES, &backend) || !backend)
        return NULL;
    PendingChallenge *r = &g_pending_challenges[g_pending_challenge_count];
    memset(r, 0, sizeof(*r));
    r->ending = ending;
    strcpy(r->id, id);
    char local[64];
    read_cstr(player ? stall_u64((uint64_t)player) : 0, local, sizeof(local));
    uint64_t list = values ? stall_u64(values) : 0;
    if (!ending) {
        r->player_count = read_cstr_array(list, r->players, RS_MAX_CHALLENGE_PLAYERS, 8);
        if (r->player_count < 0)
            r->reject = "invalid participants";
    } else {
        // Participants: {CString player, CString[] goals} (16 bytes); the local player's goals are its result.
        int64_t n = native_count(list, 16, RS_MAX_CHALLENGE_PLAYERS);
        r->local_player = -1;
        for (int64_t i = 0; i < n; i++) {
            read_cstr(stall_u64(list + (uint64_t)i * 16), r->players[i], 64);
            if (strcmp(r->players[i], local) == 0 && r->local_player < 0) {
                r->local_player = (int)i;
                r->goal_count = read_cstr_array(stall_u64(list + (uint64_t)i * 16 + 8), r->goals,
                                                SAVE_DB_MAX_CHALLENGE_GOALS, 8);
            }
        }
        r->player_count = n < 0 ? 0 : (int)n;
        uint32_t *attempt = attempt_slot(id, 0);
        r->reject = n <= 0                ? "invalid participants"
                    : r->local_player < 0 ? "local player not among the participants"
                    : r->goal_count < 0   ? "invalid goals"
                    : !attempt || !*attempt ? "challenge has not begun locally"
                                            : NULL;
    }
    ((delegate_manager_fn)manager)(&r->storage[0], (const uint64_t *)callback, 1); // copy of the VM callback
    *out = 0;
    ((request_create_fn)create)(out, stall_u64(backend + 8)); // its reference goes to the VM, as the native's
    g_pending_challenge_count++;
    return out;
}

static uint64_t *challenge_request(int ending, uint64_t caller, uint64_t *out, const char *const *id,
                                   const char *const *player, uint64_t values, uint64_t callback) {
    char id_text[96], player_text[64];
    read_cstr(id ? (uint64_t)*id : 0, id_text, sizeof(id_text));
    read_cstr(player ? (uint64_t)*player : 0, player_text, sizeof(player_text));
    uint64_t *r = strlen(id_text) < 64 && local_challenge(id_text)
                      ? local_challenge_request(ending, out, id_text, player, values, callback)
                      : NULL;
    int local = r != NULL;
    if (!r)
        r = ((challenge_request_fn)g_challenge_detour[ending].StubPtr)(out, id, player, values, callback);
    if (cfg_enabled("log_challenges") || local)
        rs_log("OrbiSkate: [+%lu ms] challenge %s '%s' player '%s' values 0x%lx callback 0x%lx -> %s request 0x%lx, from "
               "Ghidra 0x%lx",
               elapsed_ms(), ending ? "end" : "begin", id_text, player_text, (unsigned long)values,
               (unsigned long)callback, local ? "local" : "native", (unsigned long)(out ? *out : 0),
               (unsigned long)ghidra(caller));
    return r;
}

// Client tick: save, then answer each local request through the game's callback invoker.
static void update_challenge_requests(void) {
    if (!g_pending_challenge_count)
        return;
    uint64_t manager = checked_function("challenge_delegate_manager"), begin = checked_function("challenge_begin_invoke"),
             end = checked_function("challenge_end_invoke"), error_ctor = checked_function("error_construct");
    for (int k = 0; k < g_pending_challenge_count; k++) {
        PendingChallenge *r = &g_pending_challenges[k];
        uint32_t attempt = 0;
        if (!r->reject && !r->ending) {
            attempt = save_db_challenge_begin(r->id);
            uint32_t *slot = attempt_slot(r->id, 1);
            if (!attempt || !slot)
                r->reject = "attempt not saved";
            else
                *slot = attempt;
        } else if (!r->reject) {
            attempt = *attempt_slot(r->id, 0);
            const char *goals[SAVE_DB_MAX_CHALLENGE_GOALS];
            for (int i = 0; i < r->goal_count; i++)
                goals[i] = r->goals[i];
            if (!save_db_challenge_end(r->id, attempt, goals, r->goal_count))
                r->reject = "result not saved";
        }
        uint64_t error[5] = {g_base + ADDR_EMPTY_STRING, 0, 0, 0, 0};
        if (r->reject && error_ctor)
            ((error_construct_fn)error_ctor)(error, 0xc5365a61u, "OrbiSkate could not save challenge progress");
        if (r->ending && end && manager) {
            // Players array as the native: element pointers, count at -4.
            static struct {
                uint32_t capacity, count;
                const char *v[RS_MAX_CHALLENGE_PLAYERS];
            } players;
            players.capacity = players.count = (uint32_t)r->player_count;
            for (int i = 0; i < r->player_count; i++)
                players.v[i] = r->players[i];
            r->storage[1] = (uint64_t)players.v;
            ((challenge_invoke_fn)end)(error, r->storage);
        } else if (!r->ending && begin && manager) {
            ((challenge_invoke_fn)begin)(error, r->storage);
        }
        if (manager)
            ((delegate_manager_fn)manager)(&r->storage[0], NULL, 0); // release our copy
        rs_log("OrbiSkate: [+%lu ms] local challenge %s '%s' attempt %u, %d goal(s): %s", elapsed_ms(),
               r->ending ? "end" : "begin", r->id, attempt, r->goal_count, r->reject ? r->reject : "saved");
    }
    g_pending_challenge_count = 0;
}

static uint64_t *challenge_begin_hook(uint64_t *out, const char *const *id, const char *const *player, uint64_t values,
                                      uint64_t callback) {
    return challenge_request(0, (uint64_t)__builtin_return_address(0), out, id, player, values, callback);
}

static uint64_t *challenge_end_hook(uint64_t *out, const char *const *id, const char *const *player, uint64_t values,
                                    uint64_t callback) {
    return challenge_request(1, (uint64_t)__builtin_return_address(0), out, id, player, values, callback);
}

static void hook_challenge_requests(void) {
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0xc8  (20 bytes, no RIP use)
    static const uint8_t begin[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                      0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xc8, 0x00, 0x00, 0x00};
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; and rsp,-0x20  (17 bytes, no RIP use)
    static const uint8_t end[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                    0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xe4, 0xe0};
    const char *key = cfg_enabled("local_challenges") ? "local_challenges" : "log_challenges";
    install_logging_hook(key, "challenge_begin", &g_challenge_detour[0], (void *)challenge_begin_hook, begin,
                         sizeof(begin), &g_challenge_hook_installed[0]);
    install_logging_hook(key, "challenge_end", &g_challenge_detour[1], (void *)challenge_end_hook, end, sizeof(end),
                         &g_challenge_hook_installed[1]);
}

// log_challenges=1: read-only probe of the challenge owner system, from the client tick (game thread). The Flow natives
// rs_flow_challenge_select / rs_flow_challenge_lookup take ctx from TLS [fs:0 - 1168] (initialised when byte [fs:0 - 1160]
// is 0); the probe also logs [client+8] to check it is the same context. Logs when owner, ready byte or map size change.
// notes/re/progression_challenge_owner.md
#if defined(ADDR_CHALLENGES_MANAGER) // no challenge owner addresses in 1.25
static void probe_challenge_owner(uint64_t client) {
    static uint64_t last_owner = ~0ull, last_ready = ~0ull, last_count = ~0ull;
    uint64_t fs0;
    __asm__ volatile("movq %%fs:0, %0" : "=r"(fs0));
    uint64_t tls_ctx = stall_u8(fs0 - 1160) == 1 ? stall_u64(fs0 - 1168) : 0;
    uint64_t ctx = stall_u64(client + ADDR_CLIENT_CONTEXT);
    uint64_t owner = ctx + stall_u32(g_base + ADDR_CONTEXT_CHALLENGES_OFFSET);
    uint64_t ready = stall_u8(owner + ADDR_CHALLENGES_READY);
    uint64_t buckets = stall_u64(owner + ADDR_CHALLENGES_BUCKETS);
    uint64_t count = stall_u32(owner + ADDR_CHALLENGES_BUCKET_COUNT);
    if (owner == last_owner && ready == last_ready && count == last_count)
        return;
    last_owner = owner, last_ready = ready, last_count = count;
    rs_log("OrbiSkate: [+%lu ms] challenge owner: tls ctx 0x%lx, client ctx 0x%lx (%s), owner 0x%lx, ready %lu, buckets 0x%lx, "
           "bucket count %lu",
           elapsed_ms(), (unsigned long)tls_ctx, (unsigned long)ctx, tls_ctx == ctx ? "same" : "DIFFERENT",
           (unsigned long)owner, (unsigned long)ready, (unsigned long)buckets, (unsigned long)count);
    if (ready != 1 || buckets == ~0ull || count == ~0ull)
        return;
    // Nodes {char *key, value, next}, chains end at null. ponytail: logs at most 16 keys, enough to see whether it fills.
    unsigned found = 0;
    for (uint64_t b = 0; b < count && b < 4096; b++)
        for (uint64_t n = stall_u64(buckets + 8 * b); n && n != ~0ull && found < 4096; n = stall_u64(n + 16)) {
            if (found++ < 16) {
                char key[96];
                read_cstr(stall_u64(n), key, sizeof(key));
                rs_log("OrbiSkate: challenge owner: key '%s' value 0x%lx", key, (unsigned long)stall_u64(n + 8));
            }
        }
    rs_log("OrbiSkate: challenge owner: %u entr%s", found, found == 1 ? "y" : "ies");
}

// local_challenges=1: ReSkate hydrate_challenge_catalog without the neighborhood index (owner +0x100, inlined on PS4) nor
// the progress refresh. One ActivityData model per catalog challenge (RS_CHALLENGES_PATH), with its kind (map +0x60) and
// criterion group, inserted into the activity map (+0x38), then the ActivityListUpdated event the real catalog handler
// sends. The four structures below are the reflected ones, same field records on PS4 and PC.
// notes/re/progression_challenge_catalog_natives.md. Game thread only.
typedef uint64_t (*model_create_fn)(uint64_t mgr, uint64_t type, uint64_t, uint32_t, uint8_t, uint8_t);
typedef uint8_t (*model_publish_value_fn)(uint64_t mgr, uint64_t handle, uint64_t type, const void *data);
typedef void (*challenge_map_insert_fn)(uint64_t *result, uint64_t map, const char *const *key, const uint64_t *handle);
typedef void (*challenge_dispatch_fn)(uint64_t ctx, uint64_t type, const void *payload, const uint32_t *options, uint64_t);

typedef struct {
    const char *name;
    uint32_t kind, pad;
} ActivityKind;
typedef struct {
    uint64_t rewards; // reference-counted values, 0 = absent
    const char *id;
    uint64_t conditions, targets, additional_rewards;
    const char *description, *title, *feed, *short_description;
    uint32_t category;
    uint8_t completed, optional, pad[2];
} Criterion;
typedef struct {
    const char *title;
    const uint64_t *criteria;
    const char *other_title;
    const uint64_t *other_criteria;
} CriterionGroup;
typedef struct {
    uint64_t array, kind;
    const char *id, *season;
    int64_t expires;
    uint64_t added_array, criteria;
    const char *title, *description, *neighborhood;
    uint32_t priority;
    uint8_t added_flag, is_new, visible, flag, available, extra, another_flag, pad[5];
} ActivityData;
_Static_assert(sizeof(ActivityKind) == 0x10 && sizeof(CriterionGroup) == 0x20, "reflected sizes");
_Static_assert(sizeof(Criterion) == 0x50 && __builtin_offsetof(Criterion, id) == 8 &&
                   __builtin_offsetof(Criterion, category) == 0x48 && __builtin_offsetof(Criterion, completed) == 0x4c,
               "reflected Criterion");
_Static_assert(sizeof(ActivityData) == 0x60 && __builtin_offsetof(ActivityData, id) == 0x10 &&
                   __builtin_offsetof(ActivityData, criteria) == 0x30 && __builtin_offsetof(ActivityData, priority) == 0x50 &&
                   __builtin_offsetof(ActivityData, visible) == 0x56 && __builtin_offsetof(ActivityData, available) == 0x58,
               "reflected ActivityData");
#define RS_MAX_GOALS 32
typedef struct {
    uint32_t capacity, count; // native array header, just before the elements
    uint64_t v[RS_MAX_GOALS];
} HandleArray;

// The game's own lookup (inlined in rs_flow_challenge_lookup): djb2 h = c ^ h * 33, nodes {char *key, value, next}.
static uint64_t challenge_map_lookup(uint64_t map, const char *key) {
    const uint64_t *buckets = *(uint64_t *const *)map;
    uint32_t count = *(const uint32_t *)(map + 8), h = 5381;
    for (const unsigned char *c = (const unsigned char *)key; *c; c++)
        h = *c ^ (h * 33);
    for (const uint64_t *n = (const uint64_t *)buckets[h % count]; n; n = (const uint64_t *)n[2])
        if (strcmp((const char *)n[0], key) == 0)
            return n[1];
    return 0;
}

static int challenge_natives_ok(void) {
    const AddrTypeInfo *types[] = {&ADDR_ACTIVITY_DATA_TYPE, &ADDR_ACTIVITY_KIND_TYPE, &ADDR_CRITERION_GROUP_TYPE,
                                   &ADDR_CRITERION_TYPE, &ADDR_ACTIVITY_LIST_UPDATED_TYPE};
    // Record size (u16 at data +6) must match the structs above, written for the 1.29 layout. 1.30 has ActivityData 0x70
    // and Criterion 0x58, so this refuses until they are reversed again.
    const uint32_t sizes[] = {sizeof(ActivityData), sizeof(ActivityKind), sizeof(CriterionGroup), sizeof(Criterion), 0};
    for (size_t i = 0; i < sizeof(ADDR_CHALLENGE_SITES) / sizeof(ADDR_CHALLENGE_SITES[0]); i++) {
        const AddrSite *s = &ADDR_CHALLENGE_SITES[i];
        if (!readable(g_base + s->offset, s->length, NULL, NULL) || memcmp((const void *)(g_base + s->offset), s->bytes, s->length)) {
            rs_log("OrbiSkate: local_challenges: %s bytes MISMATCH, no local challenges", s->name);
            return 0;
        }
    }
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++)
        if (stall_u64(g_base + types[i]->typeinfo) != g_base + types[i]->data ||
            stall_u32(g_base + types[i]->data) != types[i]->hash) {
            rs_log("OrbiSkate: local_challenges: TypeInfo 0x%lx does not hold hash 0x%x, no local challenges",
                   (unsigned long)types[i]->typeinfo, types[i]->hash);
            return 0;
        } else if (sizes[i] && stall_u32(g_base + types[i]->data + 4) >> 16 != sizes[i]) {
            rs_log("OrbiSkate: local_challenges: type 0x%x has size 0x%x, plugin layout 0x%x, no local challenges",
                   types[i]->hash, (unsigned)(stall_u32(g_base + types[i]->data + 4) >> 16), sizes[i]);
            return 0;
        }
    return 1;
}

static void hydrate_challenges(uint64_t client) {
    static int state; // 0 unchecked, 1 natives verified, -1 refused
    static uint64_t done_buckets, done_owner;
    static uint32_t done_count;
    const SaveDbChallenge *list;
    int total = save_db_challenges(&list);
    if (state < 0 || total <= 0)
        return;
    uint64_t ctx = stall_u64(client + ADDR_CLIENT_CONTEXT);
    uint64_t owner = ctx + stall_u32(g_base + ADDR_CONTEXT_CHALLENGES_OFFSET);
    uint64_t mgr = stall_u64(owner + ADDR_CHALLENGES_MANAGER);
    uint64_t buckets = stall_u64(owner + ADDR_CHALLENGES_BUCKETS), kinds = stall_u64(owner + ADDR_CHALLENGES_KINDS);
    uint64_t count = stall_u32(owner + ADDR_CHALLENGES_BUCKET_COUNT);
    uint64_t kind_count = stall_u32(owner + ADDR_CHALLENGES_KINDS + 8);
    if (stall_u8(owner + ADDR_CHALLENGES_READY) != 1 || stall_u64(owner + ADDR_CHALLENGES_CONTEXT) != ctx || !mgr ||
        mgr == ~0ull || !buckets || buckets == ~0ull || !kinds || kinds == ~0ull || !count || count > 0x100000 ||
        !kind_count || kind_count > 0x100000)
        return;
    if (owner == done_owner && buckets == done_buckets && count == done_count)
        return; // map unchanged since our last pass
    if (!state && (state = challenge_natives_ok() ? 1 : -1) < 0)
        return;
    model_create_fn create = (model_create_fn)(g_base + ADDR_CHALLENGE_SITES[0].offset);
    model_publish_value_fn publish = (model_publish_value_fn)(g_base + ADDR_CHALLENGE_SITES[1].offset);
    challenge_map_insert_fn insert = (challenge_map_insert_fn)(g_base + ADDR_CHALLENGE_SITES[2].offset);
    challenge_dispatch_fn dispatch = (challenge_dispatch_fn)(g_base + ADDR_CHALLENGE_SITES[3].offset);
    // As ReSkate's create(): anonymous allocation (a named one reuses one model per type), then publish the value.
#define RS_CREATE(handle, type, data)                                                                                    \
    do {                                                                                                                 \
        handle = create(mgr, g_base + (type).typeinfo, 0xffffffffu, 0xffffffffu, 0, 1);                                 \
        if (handle)                                                                                                      \
            publish(mgr, handle, g_base + (type).typeinfo, data);                                                        \
    } while (0)
    uint64_t empty = g_base + ADDR_EMPTY_ARRAY, result[4];
    unsigned added = 0, new_kinds = 0, goals = 0, failed = 0, present = 0;
    uint64_t first = 0;
    for (int i = 0; i < total; i++) {
        const SaveDbChallenge *c = &list[i];
        if (challenge_map_lookup(owner + ADDR_CHALLENGES_BUCKETS, c->id)) {
            present++;
            continue;
        }
        uint64_t kind = challenge_map_lookup(owner + ADDR_CHALLENGES_KINDS, c->type);
        if (!kind) {
            ActivityKind k = {c->type, (uint32_t)c->kind, 0};
            RS_CREATE(kind, ADDR_ACTIVITY_KIND_TYPE, &k);
            if (!kind) {
                failed++;
                break;
            }
            insert(result, owner + ADDR_CHALLENGES_KINDS, &c->type, &kind);
            new_kinds++;
        }
        HandleArray required = {RS_MAX_GOALS, 0, {0}}, optional = {RS_MAX_GOALS, 0, {0}};
        for (int g = 0; g < c->goal_count && g < RS_MAX_GOALS; g++) {
            const SaveDbGoal *s = &c->goals[g];
            Criterion v = {0, s->id, 0, empty, 0, s->description_key, s->title_key, s->feed_key, s->short_description_key,
                           0, 0, (uint8_t)(s->optional != 0), {0}};
            uint64_t h;
            RS_CREATE(h, ADDR_CRITERION_TYPE, &v);
            HandleArray *to = s->optional ? &optional : &required;
            if (h)
                to->v[to->count++] = h, goals++;
        }
        CriterionGroup group_value = {"", required.v, "", optional.v};
        uint64_t group = 0, activity = 0;
        RS_CREATE(group, ADDR_CRITERION_GROUP_TYPE, &group_value);
        ActivityData data = {empty, kind, c->id, "", 0, empty, group, c->title_key[0] ? c->title_key : c->id,
                             c->description_key, c->neighborhood, 1, 0, 0, 1, 0, (uint8_t)(c->available != 0), 0, 0, {0}};
        if (group)
            RS_CREATE(activity, ADDR_ACTIVITY_DATA_TYPE, &data);
        if (!activity) {
            failed++;
            break;
        }
        insert(result, owner + ADDR_CHALLENGES_BUCKETS, &c->id, &activity);
        if (!added++)
            first = activity;
    }
#undef RS_CREATE
    if (added) { // same notification as the real catalog callback
        uint64_t payload = 0;
        const uint32_t options[3] = {0, 1, 0};
        dispatch(ctx, g_base + ADDR_ACTIVITY_LIST_UPDATED_TYPE.typeinfo, &payload, options, 0);
    }
    done_owner = owner;
    done_buckets = stall_u64(owner + ADDR_CHALLENGES_BUCKETS);
    done_count = stall_u32(owner + ADDR_CHALLENGES_BUCKET_COUNT);
    rs_log("OrbiSkate: [+%lu ms] local_challenges: owner 0x%lx, %u added (first 0x%lx), %u already present, %u new kind(s), "
           "%u criteria, %u failure(s); map now %u bucket(s)%s",
           elapsed_ms(), (unsigned long)owner, added, (unsigned long)first, present, new_kinds, goals, failed, done_count,
           added ? ", ActivityListUpdated sent" : "");
    if (failed)
        state = -1; // a model creation returned 0: stop, the log above says where
}
#else
static void probe_challenge_owner(uint64_t client) {}
static void hydrate_challenges(uint64_t client) {}
#endif

// --- Onboarding replay: ReSkate register_onboarding_hook (Extension/Profile/local_profile_runtime.cpp). After the native
// registration of an onboarding set, replays its saved play events "<id>:start" and "<id>:complete" (save_db), so a new
// profile plays the tutorial and a saved one keeps its progress. PS4 apply_onboarding takes (mgr, 0, id, count): no
// error object, no timestamp. Called from the hook, on the game's thread (CLAUDE.md exception).
// notes/re/profile_onboarding_starter.md
typedef void (*register_onboarding_fn)(uint64_t, const char *const *, uint64_t);
typedef void (*apply_onboarding_fn)(uint64_t, uint32_t, const char *, uint32_t);
static Detour g_onboarding_detour;
static volatile int g_onboarding_hook_installed;

static void register_onboarding_hook(uint64_t mgr, const char *const *wrapper, uint64_t handle) {
    static SaveDbEvent events[SAVE_DB_MAX_EVENTS];
    ((register_onboarding_fn)g_onboarding_detour.StubPtr)(mgr, wrapper, handle);
    char id[96];
    read_cstr(wrapper ? stall_u64((uint64_t)wrapper) : 0, id, sizeof(id));
    if (!mgr || !id[0] || (handle >> 32) == 0)
        return;
    uint32_t revision = 0;
    int n = save_db_play_events(events, SAVE_DB_MAX_EVENTS, &revision);
    uint64_t apply = checked_function("apply_onboarding");
    int applied = 0;
    for (int s = 0; apply && s < 2; s++) {
        char event[128];
        snprintf(event, sizeof(event), "%s%s", id, s ? ":complete" : ":start");
        for (int i = 0; i < n; i++)
            if (strcmp(events[i].id, event) == 0 && events[i].count > 0) {
                ((apply_onboarding_fn)apply)(mgr, 0, event, (uint32_t)events[i].count);
                applied++;
            }
    }
    rs_log("OrbiSkate: [+%lu ms] onboarding '%s' registered (mgr 0x%lx): %d saved event(s) replayed%s", elapsed_ms(), id,
           (unsigned long)mgr, applied, n < 0 ? " (save db still loading)" : "");
}

static void hook_register_onboarding(void) {
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x18, 0x01, 0x00, 0x00};
    install_logging_hook("replay_onboarding", "register_onboarding", &g_onboarding_detour,
                         (void *)register_onboarding_hook, displaced, sizeof(displaced),
                         &g_onboarding_hook_installed);
}


#if defined(ADDR_QUEST_MANAGER_OFFSET) // 1.29 only
// local_quests=1: saves and restores the main missions (more than ReSkate's mission_progression_override, which only
// applies states already saved). Client tick: each quest of ReSkate's list is found in the quest manager's map, its
// status component read with the game's ECS query (as rs_quest_status_consumer); Complete (4) or Claimed (5) is saved as
// 5 (the claim needs the server), and a quest saved as 5 is set to Claimed once per entity, when it is first seen.
// notes/re/progression_quests.md
static const char *const RS_QUESTS[] = {
    "Base_CH01_M01", "Base_CH01_M02", "Base_CH01_M02_B", "Base_CH01_M03", "Base_CH01_M03_B", "Base_CH01_M04",
    "Base_CH01_M05", "Base_CH02_M01", "Base_CH02_M01_B", "Base_CH02_M01_C", "Base_CH02_M02", "Base_CH02_M03",
    "Base_CH02_M03_B", "Base_CH02_M04", "Base_CH03_M01", "Base_CH03_M02", "Base_CH03_M03A", "Base_CH03_M03B",
    "Base_CH03_M04", "Base_CH03_M05", "Neighborhood_Unlock_Quest_Historica", "Neighborhood_Unlock_Quest_Financiala",
    "Ent_Intro_Q03_A", "Ent_Intro_Q03_B"};
#define RS_QUEST_COUNT (sizeof(RS_QUESTS) / sizeof(RS_QUESTS[0]))
#define RS_QUEST_CLAIMED 5

// The game's map lookup (inlined in rs_flow_quest_lookup): lower bound by strcmp, 0 if absent.
static uint64_t quest_handle(uint64_t manager, const char *id) {
    uint64_t header = manager + ADDR_QUEST_MAP, node = stall_u64(manager + ADDR_QUEST_MAP + 0x10), best = header;
    for (int depth = 0; node && node != ~0ull && depth < 64; depth++) {
        char key[64];
        read_cstr(stall_u64(node + 0x20), key, sizeof(key));
        if (strcmp(key, id) < 0) {
            node = stall_u64(node);
        } else {
            best = node;
            node = stall_u64(node + 8);
        }
    }
    char key[64];
    if (best == header)
        return 0;
    read_cstr(stall_u64(best + 0x20), key, sizeof(key));
    return strcmp(id, key) == 0 ? stall_u64(best + 0x28) : 0;
}

static void sync_quests(uint64_t client) {
    typedef void (*construct_fn)(uint64_t *, uint64_t);
    typedef void (*query_fn)(uint64_t *, uint64_t, uint64_t *, uint32_t);
    static int state; // 0 unchecked, 1 ready, -1 refused
    static uint64_t construct, query, seen[RS_QUEST_COUNT][2];
    if (!cfg_enabled("local_quests") || state < 0)
        return;
    if (!state) {
        construct = checked_function("query_context_construct");
        query = checked_function("component_query");
        state = construct && query ? 1 : -1;
        if (state < 0)
            return;
    }
    uint64_t ctx = stall_u64(client + ADDR_CLIENT_CONTEXT);
    uint32_t off = stall_u32(g_base + ADDR_QUEST_MANAGER_OFFSET);
    if (!ctx || ctx == ~0ull || !off || off > 0x1000000 || !save_db_ready())
        return;
    uint64_t manager = ctx + off;
    if (stall_u8(manager + ADDR_QUEST_READY) != 1)
        return;
    for (size_t i = 0; i < RS_QUEST_COUNT; i++) {
        uint64_t handle = quest_handle(manager, RS_QUESTS[i]);
        if (!(handle >> 32))
            continue;
        uint64_t qctx[3] = {0}, result[5] = {g_base + ADDR_QUERY_RESULT_VTABLE, 0, 0, 0, g_base + ADDR_QUEST_STATUS_TYPE};
        ((construct_fn)construct)(qctx, handle);
        result[3] = qctx[0];
        ((query_fn)query)(qctx, g_base + ADDR_QUEST_STATUS_DESCRIPTOR, result, 0);
        uint64_t component = result[2];
        if (!result[1] || !component || !readable(component + ADDR_QUEST_STATE, 4, NULL, NULL))
            continue;
        volatile int32_t *quest_state = (volatile int32_t *)(component + ADDR_QUEST_STATE);
        int32_t now = *quest_state, saved = save_db_quest(RS_QUESTS[i]);
        if (now < 0 || now > 6)
            continue;
        if (seen[i][0] != handle || seen[i][1] != component) { // new entity: restore once
            seen[i][0] = handle;
            seen[i][1] = component;
            if (saved == RS_QUEST_CLAIMED && now != RS_QUEST_CLAIMED) {
                *quest_state = RS_QUEST_CLAIMED;
                rs_log("OrbiSkate: [+%lu ms] quests: '%s' restored as claimed (was %d)", elapsed_ms(), RS_QUESTS[i], now);
                continue;
            }
        }
        if (now >= 4 && saved != RS_QUEST_CLAIMED && save_db_set_quest(RS_QUESTS[i], RS_QUEST_CLAIMED))
            rs_log("OrbiSkate: [+%lu ms] quests: '%s' state %d saved as claimed", elapsed_ms(), RS_QUESTS[i], now);
    }
}
#else
static void sync_quests(uint64_t client) {}
#endif

#if defined(ADDR_NATIVE_CONNECTED_A) // 1.29 only
// local_news=1: ReSkate local_news_runtime (news_first_hook / news_list_hook) with its offline post (config/defaults/
// news.json). The motd_v1 service never answers offline; the two getters return the local post instead. Post: 12 CString
// slots and a priority at +0x60, slots filled in the same order as the game's MotdMessage conversion (rs_news_from_motd).
// The news subscription is not ported. notes/re/profile_news.md
typedef void (*cstring_assign_fn)(uint64_t *, const char *, uint32_t);
typedef void (*news_reserve_fn)(uint64_t *, uint64_t, int);
typedef uint64_t *(*news_push_fn)(uint64_t *);
static Detour g_news_detour[2];
static volatile int g_news_installed[2];
static uint64_t g_cstring_assign, g_news_reserve, g_news_push;

static void fill_news_post(uint64_t *post) {
    static const struct {
        int slot;
        const char *text;
    } fields[] = {
        {6, "orbiskate-offline"},
        {8, "YOU'RE OFFLINE"},
        {3, "Live news is not available offline."},
        {5, "OrbiSkate plays skate. without the EA servers, so there is no live news feed.\n\nEverything else still "
            "works: skate San Van, and your skater, outfits and progress are saved on this console."},
        {11, "UI/Textures/Features/News/img_NewsSystem_Fallback_1920"},
        {9, "UI/Textures/Features/News/img_NewsSystem_Fallback_1920"},
    };
    for (int i = 0; i < 12; i++)
        post[i] = g_base + ADDR_EMPTY_STRING; // the game's empty CString: assign replaces it
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++)
        ((cstring_assign_fn)g_cstring_assign)(&post[fields[i].slot], fields[i].text, (uint32_t)strlen(fields[i].text));
    *(int32_t *)(post + 12) = 1; // priority
}

static uint64_t *news_first_hook(uint64_t *dest, const char *const *group) {
    fill_news_post(dest);
    return dest;
}

static uint64_t *news_list_hook(uint64_t *dest, const char *const *group) {
    *dest = g_base + ADDR_EMPTY_ARRAY;
    ((news_reserve_fn)g_news_reserve)(dest, 1, 0);
    fill_news_post(((news_push_fn)g_news_push)(dest));
    static volatile int logged;
    if (!__sync_lock_test_and_set(&logged, 1))
        rs_log("OrbiSkate: [+%lu ms] news: offline post returned", elapsed_ms());
    return dest;
}

static void hook_news(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r12; push rbx; sub rsp,0x30  (15 bytes, no RIP use)
    static const uint8_t first[15] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x30};
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x88  (20 bytes, no RIP use)
    static const uint8_t list[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                     0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x88, 0x00, 0x00, 0x00};
    if (!cfg_enabled("local_news"))
        return;
    g_cstring_assign = checked_function("cstring_assign");
    g_news_reserve = checked_function("news_array_reserve");
    g_news_push = checked_function("news_array_push");
    if (!g_cstring_assign || !g_news_reserve || !g_news_push)
        return;
    install_logging_hook("local_news", "news_first", &g_news_detour[0], (void *)news_first_hook, first, sizeof(first),
                         &g_news_installed[0]);
    install_logging_hook("local_news", "news_list", &g_news_detour[1], (void *)news_list_hook, list, sizeof(list),
                         &g_news_installed[1]);
}
#else
static void hook_news(void) { rs_log("OrbiSkate: local_news: no address for this game version"); }
#endif

// --- Client tick (notes/re/runtime_client_tick.md). Everything below runs on the game thread, inside rs_client_update. ---
// Game functions are called only from here (CLAUDE.md).

typedef void (*client_update_fn)(uint64_t, uint64_t);
typedef void (*local_level_request_fn)(uint64_t, void *, void *, uint32_t);
typedef void *(*string_assign_fn)(void *, const char *, uint32_t);
typedef void (*level_description_destroy_fn)(void *);

static Detour g_update_detour;
static volatile int g_update_hook_installed;

#define RS_SPLASH_LEVEL "levels/Game/DingoLevel_Splash/DingoLevel_Splash"
#define RS_ROOT_LEVEL "Levels/Game/DingoLevel_Root/DingoLevel_Root"
#define RS_BAM_LEVEL "levels/game/BAM_LevelRoot/BAM_LevelRoot"

static int ieq(const char *a, const char *b) {
    for (; *a && *b; a++, b++)
        if ((*a | 0x20) != (*b | 0x20)) // ASCII letters, '/' and '_' only in these names
            return 0;
    return *a == *b;
}


// Logs a LevelDescription: raw 0x30 bytes, its four strings and its attribute array (key/value pairs).
static void log_description(uint64_t d) {
    dump_bytes("desc", d, 0x30);
    static const char *const fields[] = {"start +0x08", "asset +0x10", "lm_start +0x18", "lm_level +0x20"};
    for (int i = 0; i < 4; i++) {
        uint64_t sp = 0;
        char str[160] = "";
        if (read_u64(d + 8 + 8 * (uint64_t)i, &sp))
            read_cstr(sp, str, sizeof(str));
        rs_log("OrbiSkate:   desc %s = 0x%lx '%s'", fields[i], (unsigned long)ghidra(sp), str);
    }
    uint64_t attrs = 0;
    if (read_u64(d, &attrs)) {
        uint64_t n = stall_u32(attrs - 4) & 0x7fffffff;
        rs_log("OrbiSkate:   desc attributes +0x00 = 0x%lx, count %lu", (unsigned long)ghidra(attrs), (unsigned long)n);
        for (uint64_t i = 0; i < n && i < 16; i++) {
            char k[96] = "", v[96] = "";
            read_cstr(stall_u64(attrs + 16 * i), k, sizeof(k));
            read_cstr(stall_u64(attrs + 16 * i + 8), v, sizeof(v));
            rs_log("OrbiSkate:     attribute %lu: '%s' = '%s'", (unsigned long)i, k, v);
        }
    }
}

// Registry metadata of a level by asset name (case-insensitive, as the game compares), 0 if absent.
// log_all: also log every registered name (once, for the test log).
static uint64_t find_level(const char *asset, int log_all) {
    uint64_t reg = 0, begin = 0, end = 0;
    if (!read_u64(g_base + ADDR_LEVEL_REGISTRY, &reg) || !reg || !read_u64(reg + ADDR_REGISTRY_BEGIN, &begin) ||
        !read_u64(reg + ADDR_REGISTRY_END, &end) || end < begin || (end - begin) / 8 > 4096 ||
        (begin && !readable(begin, end - begin, NULL, NULL)))
        return 0;
    uint64_t found = 0;
    for (uint64_t it = begin; it < end; it += 8) {
        uint64_t meta = *(const volatile uint64_t *)it, name_ptr = 0;
        char name[160];
        if (!read_u64(meta + ADDR_LEVEL_META_NAME, &name_ptr))
            continue;
        read_cstr(name_ptr, name, sizeof(name));
        if (log_all)
            rs_log("OrbiSkate:   level %lu: %s", (unsigned long)((it - begin) / 8), name);
        if (!found && ieq(name, asset))
            found = meta;
    }
    return found;
}

// Test A: ask the game to load DingoLevel_Root + BAM_LevelRoot, as ReSkate's queue_menu_bam()/submit_local().
static void request_menu_bam(uint64_t client) {
    uint64_t slot = 0;
    if (!read_u64(*(const volatile uint64_t *)client + ADDR_CLIENT_VTABLE_LEVEL_REQUEST, &slot) ||
        slot != g_base + find_site("local_level_request")->offset) {
        rs_log("OrbiSkate: level_request: client vtable +0x%x = 0x%lx, not rs_local_level_request, nothing requested",
               ADDR_CLIENT_VTABLE_LEVEL_REQUEST, (unsigned long)slot);
        return;
    }
    rs_log("OrbiSkate: level registry:");
    int lm_none = strcmp(g_lm_level, "none") == 0;
    const char *lm_path = strcmp(g_lm_level, "bam") == 0 ? RS_BAM_LEVEL : g_lm_level;
    uint64_t root = find_level(RS_ROOT_LEVEL, 1), bam = lm_none ? 0 : find_level(lm_path, 0);
    uint64_t root_name = 0, bam_name = 0;
    if (!root || !read_u64(root + ADDR_LEVEL_META_NAME, &root_name) ||
        (!lm_none && (!bam || !read_u64(bam + ADDR_LEVEL_META_NAME, &bam_name)))) {
        rs_log("OrbiSkate: level_request: root 0x%lx / lm_level '%s' 0x%lx not registered, nothing requested",
               (unsigned long)root, lm_none ? "none" : lm_path, (unsigned long)bam);
        return;
    }
    uint8_t flag = *(const volatile uint8_t *)(root + ADDR_LEVEL_META_FLAG);
    // LevelDescription, init inlined on PS4 (sentinels), strings set with the game's own assign, as submit_local().
    uint64_t desc[6] = {g_base + ADDR_EMPTY_ARRAY, g_base + ADDR_EMPTY_STRING, g_base + ADDR_EMPTY_STRING,
                        g_base + ADDR_EMPTY_STRING, g_base + ADDR_EMPTY_STRING, 0};
    string_assign_fn assign = (string_assign_fn)(g_base + find_site("string_assign")->offset);
    assign(&desc[2], (const char *)root_name, (uint32_t)strlen((const char *)root_name)); // +0x10 asset
    if (!lm_none)
        assign(&desc[4], (const char *)bam_name, (uint32_t)strlen((const char *)bam_name)); // +0x20 lm_level
    ((uint8_t *)desc)[0x2c] = flag;
    rs_log("OrbiSkate: [+%lu ms] level_request: %s + %s, flag %u, calling rs_local_level_request(0x%lx)", elapsed_ms(),
           (const char *)root_name, lm_none ? "(no lm_level)" : (const char *)bam_name, flag, (unsigned long)client);
    ((local_level_request_fn)(g_base + find_site("local_level_request")->offset))(client, desc, NULL, 0);
    ((level_description_destroy_fn)(g_base + find_site("level_description_destroy")->offset))(desc);
    rs_log("OrbiSkate: [+%lu ms] level_request: returned", elapsed_ms());
}

// Test B (request_baseline=1): after our level change the client sits in state 9, spawn phase 3, baseline byte 75 = 1,
// and the server counts its connection as already served (run 426). Send the "ready for baseline" request 0x374c6ead
// once, built as rs_client_ghost_request_baseline does (without its two other calls), so the server answers with
// 0x29a75d1a, whose final batch clears byte 75 (notes/re/runtime_client_tick.md, "Baseline handshake").
typedef void (*send_message_fn)(uint64_t, void *);

static void request_baseline(uint64_t client) {
    static int sent, refused;
    if (sent || refused || !cfg_enabled("request_baseline"))
        return;
    uint64_t flags = stall_u32(g_base + ADDR_SPAWN_BASELINE_FLAGS);
    if (stall_u32(stall_u64(client + 0xc8) + 0x3978) != 3 || flags == ~0ull || ((flags >> 8) & 0xff) != 1 || (flags >> 24) != 0)
        return;
    uint64_t cg = g_base + ADDR_CLIENT_GHOST_MANAGER, id = ghost_level_id(cg), server_id = ghost_level_id(g_base + ADDR_SERVER_GHOST_MANAGER);
    if (id == ~0ull || id != server_id)
        return;
    uint64_t at = g_base + ADDR_REQUEST_BASELINE_CODE;
    if (!readable(at, sizeof(ADDR_REQUEST_BASELINE_CODE_BYTES), NULL, NULL) ||
        memcmp((const void *)at, ADDR_REQUEST_BASELINE_CODE_BYTES, sizeof(ADDR_REQUEST_BASELINE_CODE_BYTES)) != 0) {
        refused = 1;
        rs_log("OrbiSkate: request_baseline: bytes of rs_client_ghost_request_baseline MISMATCH, nothing sent");
        return;
    }
    uint64_t ctx = stall_u64(cg + 0x22d8);
    uint64_t sender = stall_u64(stall_u64(ctx + stall_u32(g_base + ADDR_CONTEXT_SENDER_OFFSET)) + 0x58);
    uint64_t send = stall_u64(stall_u64(sender) + 0x160);
    if (ctx == ~0ull || !sender || sender == ~0ull || send < g_base || send >= g_seg_end) {
        refused = 1;
        rs_log("OrbiSkate: request_baseline: sender 0x%lx / send 0x%lx not usable, nothing sent", (unsigned long)sender,
               (unsigned long)send);
        return;
    }
    uint8_t msg[0x48] __attribute__((aligned(16))) = {0};
    *(uint64_t *)(msg + 0x00) = g_base + ADDR_BASELINE_REQUEST_VTABLE;
    *(uint64_t *)(msg + 0x08) = 0x374c6ead67772b37ull;
    *(uint32_t *)(msg + 0x10) = 0xff;
    *(uint32_t *)(msg + 0x2c) = 2;
    *(uint32_t *)(msg + 0x40) = (uint32_t)id;
    sent = 1; // once per process
    rs_log("OrbiSkate: [+%lu ms] request_baseline: level id %lu, flags 0x%lx, sender 0x%lx send Ghidra 0x%lx", elapsed_ms(),
           (unsigned long)id, (unsigned long)flags, (unsigned long)sender, (unsigned long)ghidra(send));
    ((send_message_fn)send)(sender, msg);
    rs_log("OrbiSkate: [+%lu ms] request_baseline: returned, flags now 0x%lx", elapsed_ms(),
           (unsigned long)stall_u32(g_base + ADDR_SPAWN_BASELINE_FLAGS));
}

// enable_chunks=1: PlayGo reports locus 0 for every chunk on this install (run 434), so the game's enable pass
// rs_playgo_enable_local_chunks skipped the defaultinstallpackage chunks (sub-level superbundles). Redo that pass for the
// entries it skipped, without the locus test, with the same arguments (notes/re/runtime_playgo_chunks.md). Game thread only.
typedef void (*enable_chunk_fn)(uint64_t, const char *, uint32_t, const char *);
static void enable_install_chunks(void) {
    uint64_t mgr = stall_u64(g_base + ADDR_SUPERBUNDLE_MANAGER_PTR);
    const AddrSite *site = find_site("superbundle_enable_chunk");
    uint64_t fn = g_base + site->offset;
    if (stall_u64(mgr) != g_base + ADDR_SUPERBUNDLE_VTABLE || stall_u64(stall_u64(mgr) + 0x128) != fn ||
        memcmp((const void *)fn, site->bytes, site->length) != 0 || stall_u8(g_base + ADDR_CHUNK_NAME_SUFFIX) != 0) {
        rs_log("OrbiSkate: enable_chunks: manager 0x%lx vtable Ghidra 0x%lx or slot +0x128 or bytes MISMATCH, nothing enabled",
               (unsigned long)mgr, (unsigned long)ghidra(stall_u64(mgr)));
        return;
    }
    uint64_t it = stall_u64(mgr + 0x148), it_end = stall_u64(mgr + 0x150);
    unsigned count = 0;
    for (unsigned h = 0; it < it_end && h < 16; it += 8, h++) {
        uint64_t holder = stall_u64(stall_u64(stall_u64(it) + 0x58) + 0x28);
        uint64_t c = stall_u64(holder + 0x28), c_end = stall_u64(holder + 0x30);
        for (unsigned k = 0; c < c_end && k < 64; c += 8, k++) {
            uint64_t chunk = stall_u64(c);
            char name[160];
            read_sso(chunk + 0x100, name, sizeof(name));
            uint32_t type = (uint32_t)stall_u32(chunk + 0x118);
            if (stall_u8(chunk + 0x168) == 0) {
                char base_name[160];
                strncpy(base_name, name, sizeof(base_name) - 1);
                base_name[sizeof(base_name) - 1] = 0;
                char *cut = strrchr(base_name, '_');
                if (type != 0x19 && cut)
                    *cut = 0;
                rs_log("OrbiSkate: [+%lu ms] enable_chunks: chunk %u.%u '%s' (base '%s') type 0x%x, calling vtable[+0x128]",
                       elapsed_ms(), h, k, name, base_name, type);
                ((enable_chunk_fn)fn)(mgr, base_name, type, (const char *)(g_base + ADDR_CHUNK_NAME_SUFFIX));
                *(volatile uint8_t *)(chunk + 0x168) = 1;
                count++;
            }
        }
    }
    rs_log("OrbiSkate: [+%lu ms] enable_chunks: %u chunk(s) enabled", elapsed_ms(), count);
    probe_playgo();
}

// Local-profile readiness, as ReSkate's entitlements_ready_hook (true once the profile is active) and load_events_hook
// (hydrate, then ready) do for a profile with no saved data. On PS4 both "ready" reads are inlined (mgr+0x220: 5 sites,
// notes/re/profile_entitlements.md; mgr+0xc8 in 1.30, notes/re/profile_play_events.md), so set the byte the server
// response would set (rs_entitlements_on_response / rs_play_event_on_load write 1). Each manager is rebuilt with 0 per level
// context, so this runs every tick while present and 0. Game thread only.
static void set_ready_byte(const char *name, uint64_t mgr, uint64_t present_off, uint64_t ready_off) {
    static uint64_t logged[2];
    if (stall_u8(mgr + present_off) != 1 || stall_u8(mgr + ready_off) != 0)
        return;
    *(volatile uint8_t *)(mgr + ready_off) = 1;
    int k = name[0] == 'e';
    if (logged[k] != mgr) {
        logged[k] = mgr;
        rs_log("OrbiSkate: [+%lu ms] %s: manager 0x%lx, +0x%lx set to 1 (was 0)", elapsed_ms(), name, (unsigned long)mgr,
               (unsigned long)ready_off);
    }
}

// Saved play events, as ReSkate's load_events_hook / send_event_hook (hydrate, cache_event, refresh_graphs): hand them to
// rs_play_event_on_load (the getPlayEvents response handler) as a successful response. It inserts each event into the
// manager's map, refreshes the graph and sets the ready byte (+0xc8) = 1. Called again with the full list whenever the saved table changes
// (a send) or the manager is rebuilt. The handler only reads the list and copies the strings; the nodes are ours.
// notes/re/profile_play_events.md, 1.30 offsets in notes/re/00_port_130.md. Game thread only.
typedef struct {
    uint64_t w[2];
    uint64_t allocator;
} NativeString; // Engine/Game/Abi/native_string.h
typedef struct EventNode {
    struct EventNode *next, *prev;
    NativeString id, context;
    uint64_t timestamp;
    int32_t count, pad;
} EventNode;
_Static_assert(sizeof(EventNode) == 0x50 && __builtin_offsetof(EventNode, id) == 0x10 &&
                   __builtin_offsetof(EventNode, context) == 0x28 && __builtin_offsetof(EventNode, count) == 0x48,
               "ReSkate NativeEvent at node +0x10");
typedef void (*play_event_on_load_fn)(void *error, uint64_t *list, uint64_t *manager);

static void native_string(NativeString *s, const char *text) {
    size_t n = strlen(text);
    memset(s, 0, sizeof(*s));
    if (n < 16) {
        memcpy(s, text, n);
        ((uint8_t *)s)[15] = (uint8_t)(15 - n);
    } else {
        s->w[0] = (uint64_t)text;
        s->w[1] = (uint64_t)n | ((uint64_t)(n | 0x80000000u) << 32);
    }
}

static void hydrate_play_events(uint64_t mgr) {
    static SaveDbEvent events[SAVE_DB_MAX_EVENTS];
    static EventNode nodes[SAVE_DB_MAX_EVENTS];
    static uint64_t done_mgr;
    static uint32_t done_rev;
    static int refused;
    if (stall_u8(mgr + ADDR_PLAY_EVENTS_PRESENT) != 1)
        return;
    uint8_t ready = stall_u8(mgr + ADDR_PLAY_EVENTS_READY);
    uint32_t rev = 0;
    int n = cfg_enabled("save_db") ? save_db_play_events(events, SAVE_DB_MAX_EVENTS, &rev) : 0;
    if (n < 0 || (ready && mgr == done_mgr && rev == done_rev))
        return; // save thread still loading (ready stays 0 until then), or nothing new
    const AddrSite *site = find_site("play_event_on_load");
    uint64_t fn = site ? g_base + site->offset : 0;
    if (!refused && (!site || memcmp((const void *)fn, site->bytes, site->length) != 0)) {
        refused = 1;
        rs_log("OrbiSkate: play_events: rs_play_event_on_load bytes MISMATCH, saved events not loaded");
    }
    if (refused) {
        set_ready_byte("play_events", mgr, ADDR_PLAY_EVENTS_PRESENT, ADDR_PLAY_EVENTS_READY);
        done_mgr = mgr;
        done_rev = rev;
        return;
    }
    EventNode head = {.next = &head, .prev = &head};
    for (int i = 0; i < n; i++) {
        EventNode *e = &nodes[i];
        native_string(&e->id, events[i].id);
        native_string(&e->context, events[i].context);
        e->timestamp = events[i].timestamp;
        e->count = events[i].count;
        e->pad = 0;
        e->prev = head.prev;
        e->next = &head;
        head.prev->next = e;
        head.prev = e;
    }
    struct {
        uint64_t message; // null: nothing to free
        uint64_t unused[3];
        int32_t code; // +0x20, 0 = success
        int32_t pad;
    } error = {0};
    uint64_t list[2] = {(uint64_t)&head, 0}; // no control block: the handler frees nothing
    uint64_t manager = mgr;
    ((play_event_on_load_fn)fn)(&error, list, &manager);
    rs_log("OrbiSkate: [+%lu ms] play_events: manager 0x%lx, %d saved event(s) loaded (revision %u), ready %lu (was %u)",
           elapsed_ms(), (unsigned long)mgr, n, rev, (unsigned long)stall_u8(mgr + ADDR_PLAY_EVENTS_READY), ready);
    done_mgr = mgr;
    done_rev = rev;
}

// The entitlement request/response end with rs_cgm_on_entitlements_ready(cgm): once ready, it clears cgm+0x358 and sends
// the client game manager's message. The request ran at boot before the byte above was set, and offline no response comes:
// call it as they do. Game thread only.
typedef void (*cgm_notify_fn)(uint64_t);
static void notify_entitlements(uint64_t ent) {
    static int refused;
    uint64_t cgm = stall_u64(g_base + ADDR_CLIENT_GAME_MANAGER);
    if (refused || !cgm || cgm == ~0ull || stall_u8(ent + ADDR_ENTITLEMENTS_READY) != 1 ||
        stall_u8(cgm + ADDR_CGM_WAIT_ENTITLEMENTS) != 1)
        return;
    const AddrSite *site = find_site("cgm_on_entitlements_ready");
    uint64_t fn = g_base + site->offset;
    if (memcmp((const void *)fn, site->bytes, site->length) != 0) {
        refused = 1;
        rs_log("OrbiSkate: notify_entitlements: bytes MISMATCH, nothing called");
        return;
    }
    rs_log("OrbiSkate: [+%lu ms] notify_entitlements: cgm 0x%lx +0x358 = 1, +0x2c0 0x%lx, +0x2d8 0x%lx, calling", elapsed_ms(),
           (unsigned long)cgm, (unsigned long)stall_u64(cgm + 0x2c0), (unsigned long)stall_u64(cgm + 0x2d8));
    ((cgm_notify_fn)fn)(cgm);
    refused = stall_u8(cgm + ADDR_CGM_WAIT_ENTITLEMENTS) != 0; // its own manager lookup said no: do not call every tick
    rs_log("OrbiSkate: [+%lu ms] notify_entitlements: returned, +0x358 = %lu%s", elapsed_ms(),
           (unsigned long)stall_u8(cgm + ADDR_CGM_WAIT_ENTITLEMENTS), refused ? ", not called again" : "");
}

static void local_profile_ready(uint64_t client) {
    uint64_t ctx = stall_u64(client + ADDR_CLIENT_CONTEXT);
    uint64_t ent = ctx + stall_u32(g_base + ADDR_CONTEXT_ENTITLEMENTS_OFFSET);
    if (cfg_enabled("local_entitlements")) {
        set_ready_byte("entitlements", ent, ADDR_ENTITLEMENTS_PRESENT, ADDR_ENTITLEMENTS_READY);
        if (cfg_enabled("notify_entitlements"))
            notify_entitlements(ent);
    }
    if (cfg_enabled("local_play_events"))
        hydrate_play_events(ctx + stall_u32(g_base + ADDR_CONTEXT_PLAY_EVENTS_OFFSET));
}

// Logs ticks slower than RS_TICK_GAP_US (at most one line a second), to timestamp stutters against the rest of the log.
#define RS_TICK_GAP_US 50000u
static void log_tick_gap(uint64_t client) {
    static uint64_t last_us, last_log_us;
    uint64_t now = sceKernelGetProcessTime();
    uint64_t gap = last_us ? now - last_us : 0;
    last_us = now;
    if (gap >= RS_TICK_GAP_US && now - last_log_us >= 1000000u) {
        last_log_us = now;
        rs_log("OrbiSkate: [+%lu ms] slow tick: %lu ms since the previous one (client state %u)", elapsed_ms(),
               (unsigned long)(gap / 1000), *(const volatile uint32_t *)(client + ADDR_CLIENT_STATE));
    }
}

// Every readable()/stall_*() is a syscall (sceKernelQueryMemoryProtection): the per-tick upkeep below made about 17 per
// frame. It runs once every RS_TICK_MAINTENANCE_PERIOD ticks (about 0.5 s at 60 fps) instead.
#define RS_TICK_MAINTENANCE_PERIOD 32u

static void on_client_tick(uint64_t client) {
    static int logged_client, requested, on_splash;
    static uint32_t last_state = ~0u, last_type = ~0u;
    static uint64_t last_asset = ~0ull, checked_client;
    static unsigned ticks;
    if (client != checked_client) { // the client object stays mapped: check it once
        if (!readable(client, ADDR_CLIENT_DESCRIPTION + 0x30, NULL, NULL))
            return;
        checked_client = client;
    }
    uint64_t vtable = *(const volatile uint64_t *)client;
    int ours = vtable == g_base + ADDR_ENGINE_CLIENT_VTABLE;
    if (ours)
        g_client = client;
    if (!logged_client) {
        logged_client = 1;
        rs_log("OrbiSkate: [+%lu ms] client 0x%lx vtable 0x%lx (Ghidra 0x%lx), expected 0x%lx: %s", elapsed_ms(),
               (unsigned long)client, (unsigned long)vtable, (unsigned long)(vtable - g_base + 0x1000000),
               (unsigned long)(g_base + ADDR_ENGINE_CLIENT_VTABLE), ours ? "MATCH" : "MISMATCH");
    }
    if (!ours)
        return;
    log_tick_gap(client);
    init_starter_loadout();
    update_challenge_requests();
    if (ticks++ % RS_TICK_MAINTENANCE_PERIOD == 0) {
        local_profile_ready(client);
        maintain_skater_slots();
        unlock_active_neighborhoods();
        if (cfg_enabled("log_challenges"))
            probe_challenge_owner(client);
        if (cfg_enabled("local_challenges"))
            hydrate_challenges(client);
        hydrate_user_values();
        sync_quests(client);
    }
    uint32_t state = *(const volatile uint32_t *)(client + ADDR_CLIENT_STATE);
    uint32_t type = *(const volatile uint32_t *)(client + ADDR_CLIENT_GAME_TYPE);
    uint64_t asset = *(const volatile uint64_t *)(client + ADDR_CLIENT_DESCRIPTION + 0x10);
    if (state != last_state || type != last_type || asset != last_asset) {
        char level[160], lm[160];
        last_state = state, last_type = type, last_asset = asset;
        read_cstr(asset, level, sizeof(level));
        read_cstr(*(const volatile uint64_t *)(client + ADDR_CLIENT_DESCRIPTION + 0x20), lm, sizeof(lm));
        on_splash = ieq(level, RS_SPLASH_LEVEL);
        g_on_splash = on_splash && !requested;
        rs_log("OrbiSkate: [+%lu ms] client state %u, game type %u, level '%s', lm '%s'", elapsed_ms(), state, type, level, lm);
        if (on_splash && state == 13 && !requested) { // the game's own splash description, to compare with our request
            rs_log("OrbiSkate: splash description at client+0x%x:", ADDR_CLIENT_DESCRIPTION);
            log_description(client + ADDR_CLIENT_DESCRIPTION);
        }
    }
    if (state == 13 && !on_splash && !g_trace_on && cfg_enabled("expr_trace")) {
        g_trace_on = 1; // the expression hooks are installed with starter_loadout=1
        rs_log("OrbiSkate: [+%lu ms] expr_trace: armed", elapsed_ms());
    }
    if (state == 9 && requested && !on_splash) // only the state 9 after our level change (run 427 fired on the splash)
        request_baseline(client);
    // FTUE_Island leaves state 9 before the watcher starts (run 431): probe the ghosts here, once a second, read only.
    static unsigned long last_ghost_probe;
    if (state == 9 && requested && !on_splash && !g_watcher_started && elapsed_ms() - last_ghost_probe >= 1000) {
        uint64_t cg = g_base + ADDR_CLIENT_GHOST_MANAGER;
        last_ghost_probe = elapsed_ms();
        rs_log("OrbiSkate: [+%lu ms] tick state 9: client ghost +0x7c80 = 0x%lx, flags 0x0d2fc074..77 = 0x%lx", last_ghost_probe,
               (unsigned long)stall_u32(cg + 0x7c80), (unsigned long)stall_u32(g_base + ADDR_SPAWN_BASELINE_FLAGS));
        probe_pending_ghosts(cg);
    }
    // Game type 0 = single player, 1 = hosted (the PS4 splash runs hosted, test A log). ReSkate accepts 1 only with this
    // process's own local server; the server/connection checks are not mapped on PS4, offline there is no remote one.
    if (requested || !on_splash || (state != 13 && state != 21) || type > 1 ||
        !(cfg_enabled("level_request") || g_session_fail_seen))
        return;
    // On the splash PlayGo's own enable pass is long done; leave the manager 1 s before the request uses the chunks.
    static unsigned long chunks_enabled_ms;
    if (cfg_enabled("enable_chunks") && !chunks_enabled_ms) {
        chunks_enabled_ms = elapsed_ms() | 1;
        enable_install_chunks();
    }
    if (chunks_enabled_ms && elapsed_ms() - chunks_enabled_ms < 1000)
        return;
    uint64_t context = 0;
    if (!read_u64(client + ADDR_CLIENT_CONTEXT, &context) || !readable(g_base + ADDR_CONTEXT_BUS_OFFSET, 4, NULL, NULL))
        return;
    uint64_t active = context + *(const volatile uint32_t *)(g_base + ADDR_CONTEXT_BUS_OFFSET) + ADDR_BUS_ACTIVE;
    if (!readable(active, 1, NULL, NULL) || !*(const volatile uint8_t *)active)
        return; // rs_local_level_request would post to address 0x20
    requested = 1; // once per process, as ReSkate's startup load
    g_on_splash = 0;
    request_menu_bam(client);
}

// Opt-in logging hook on rs_local_level_request (hook_level_request=1): logs every call (the game's and ours) with the
// LevelDescription it receives, then calls the original unchanged. The message the function builds is a copy of this
// description plus p3/p4 (non-hosted branch) and flags derived from the asset (notes/re/runtime_level_request.md).
static Detour g_request_detour;
static volatile int g_request_hook_installed;


static void local_level_request_hook(uint64_t client, void *desc, void *p3, uint32_t p4) {
    uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    uint64_t d = (uint64_t)desc, vt = 0;
    read_u64(client, &vt);
    rs_log("OrbiSkate: [+%lu ms] rs_local_level_request(client 0x%lx vtable Ghidra 0x%lx, desc 0x%lx, p3 0x%lx, p4 0x%x) from Ghidra 0x%lx",
           elapsed_ms(), (unsigned long)client, (unsigned long)ghidra(vt), (unsigned long)d, (unsigned long)(uint64_t)p3, p4,
           (unsigned long)ghidra(ret));
    log_description(d);
    if (p3)
        dump_bytes("p3", (uint64_t)p3, 0x40);
    ((local_level_request_fn)g_request_detour.StubPtr)(client, desc, p3, p4);
}

static void hook_local_level_request(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; push rax  (14 bytes, no RIP use)
    static const uint8_t displaced[14] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50};
    install_logging_hook("hook_level_request", "local_level_request", &g_request_detour, (void *)local_level_request_hook,
                         displaced, sizeof(displaced), &g_request_hook_installed);
}

static void client_update_hook(uint64_t client, uint64_t update) {
    ((client_update_fn)g_update_detour.StubPtr)(client, update);
    on_client_tick(client);
}

static void hook_client_update(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0x4a8 (1.25) / 0x1c8 (1.29, 1.30)
#if defined(PS4_VERSION_125)
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xa8, 0x04, 0x00, 0x00};
#else
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xc8, 0x01, 0x00, 0x00};
#endif
    static const char *const callees[] = {"local_level_request", "string_assign", "level_description_destroy"};
    if (cfg_enabled("level_request") || cfg_enabled("session_fail_bam"))
        for (size_t i = 0; i < sizeof(callees) / sizeof(callees[0]); i++) {
            const AddrSite *site = find_site(callees[i]);
            uintptr_t at = g_base + site->offset;
            if (!readable(at, site->length, NULL, NULL) || memcmp((const void *)at, site->bytes, site->length) != 0) {
                rs_log("OrbiSkate: level_request: %s bytes MISMATCH, client_tick not hooked", callees[i]);
                return;
            }
        }
    const char *key = (cfg_enabled("session_fail_bam") || cfg_enabled("level_request")) ?
                      (cfg_enabled("client_tick") ? "client_tick" : "session_fail_bam") : "client_tick";
    install_logging_hook(key, "client_update", &g_update_detour, (void *)client_update_hook, displaced,
                         sizeof(displaced), &g_update_hook_installed);
}

static volatile int g_plugin_inited = 0;

static int32_t do_plugin_init(void) {
    if (__sync_lock_test_and_set(&g_plugin_inited, 1))
        return 0;

    g_t0_us = sceKernelGetProcessTime();
    rs_log("OrbiSkate loaded (init called)");

    // Read-only on the game: no hook, no memory write.
    if (!find_main_module()) {
        rs_log("OrbiSkate: main module not found");
        return 0;
    }
    rs_log("OrbiSkate: main module base = 0x%lx, end = 0x%lx", (unsigned long)g_base, (unsigned long)g_seg_end);

    uintptr_t sig = g_base + ADDR_SIGNATURE_OFFSET;
    if (!readable(sig, sizeof(ADDR_SIGNATURE), NULL, NULL)) {
        rs_log("OrbiSkate: signature address 0x%lx not readable", (unsigned long)sig);
        return 0;
    }
    if (memcmp((const void *)sig, ADDR_SIGNATURE, sizeof(ADDR_SIGNATURE)) != 0) {
        const uint8_t *b = (const uint8_t *)sig;
        rs_log("OrbiSkate: build non supportée (signature at 0x%lx: %02x %02x %02x %02x ...)", (unsigned long)sig,
               b[0], b[1], b[2], b[3]);
        return 0;
    }
#if defined(PS4_VERSION_125)
    rs_log("OrbiSkate: build 1.25 détectée (signature OK)");
#elif defined(PS4_VERSION_130)
    rs_log("OrbiSkate: build 1.30 détectée (signature OK)");
#else
    rs_log("OrbiSkate: build 1.29 détectée (signature OK)");
#endif
    load_config();
    // File I/O only, on its own thread: never touches the game.
    if (cfg_enabled("save_db") && !save_db_start(cfg_enabled("local_challenges")))
        rs_log("OrbiSkate: save db: scePthreadCreate failed");
    verify_sites();
    patch_np_account_id();
    patch_login_manager();
    patch_flow();
    patch_readiness();
    patch_async_prepare(); // checks the function's first 32 bytes, before the hook below displaces 20 of them (run 451)
    hook_async_prepare();
    hook_menu_expression();
    hook_menu_execute();
    hook_client_update();
    hook_expressions();
    patch_trigger_natives(); // after hook_expressions: needs the running-expression record
    hook_play_event_send();
    hook_user_value_save();
    hook_loadouts();
    hook_news();
    hook_challenge_requests();
    hook_register_onboarding();
    hook_models_publish();
    hook_local_level_request(); // after hook_client_update, which checks the original bytes of local_level_request

    uint64_t backend_services = 0;
    if (!read_u64(g_base + ADDR_ENGINE_BACKEND_SERVICES, &backend_services)) {
        rs_log("OrbiSkate: backend_services slot unreadable");
        return 0;
    }
    rs_log("OrbiSkate: backend_services = 0x%lx", (unsigned long)backend_services);

    // Reached only if the module was found, the signature matched and the read worked.
    rs_notify("OrbiSkate Loaded");
    rs_log("OrbiSkate: OrbiSkate Loaded (notification sent)");

    return 0;
}

int32_t attr_public plugin_load(int32_t argc, const char *argv[]) {
    return do_plugin_init();
}

int32_t attr_public plugin_start(int32_t argc, const char *argv[]) {
    return do_plugin_init();
}

int32_t attr_public module_start(int64_t argc, const void *args) {
    return do_plugin_init();
}

int32_t attr_public plugin_unload(int32_t argc, const char *argv[]) {
    return 0;
}

int32_t attr_public plugin_stop(int32_t argc, const char *argv[]) {
    return 0;
}

int32_t attr_public module_stop(int64_t argc, const void *args) {
    return 0;
}

