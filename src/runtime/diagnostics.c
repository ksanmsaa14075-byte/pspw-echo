// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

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

uint64_t ghost_level_id(uint64_t mgr) {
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
volatile int g_watcher_started;
void probe_pending_ghosts(uint64_t mgr) {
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
void read_sso(uint64_t s, char *out, size_t n) {
    uint64_t flag = stall_u8(s + 0xf);
    if (flag != ~0ull && (flag & 0x80)) {
        read_cstr(stall_u64(s), out, n);
        return;
    }
    read_cstr(s, out, n < 17 ? n : 17);
}

// Read-only: which install chunks are enabled and what PlayGo reported (notes/re/runtime_playgo_chunks.md).
void probe_playgo(void) {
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
#define RS_TRACE_SLOTS 8192u // 512 were full 25 s after arming (run of 2026-10-19)
typedef struct {
    volatile uint32_t key, count, pc;
    volatile uint64_t resource;
    uint32_t logged, seen;
} TraceSlot;
static TraceSlot g_trace[RS_TRACE_SLOTS];
volatile int g_trace_on; // set by the client tick once our level is in state 13

void trace_expression(uint64_t vm, uint32_t pc) {
    if (!g_trace_on)
        return;
    uint64_t current = *(const volatile uint64_t *)(vm + ADDR_VM_RESOURCE);
    uint32_t key = current ? *(const volatile uint32_t *)(current + ADDR_EXPRESSION_KEY) : 0;
    if (!key)
        return;
    for (uint32_t i = 0, h = (key * 2654435761u) >> 19; i < 32; i++) { // ponytail: fixed table, full = graph dropped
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

// The travel graphs (ReSkate local_travel_request_map keys) and the ferry menu's matchmaker poll, written whole to
// /data/OrbiSkate/expr_<key>.bin for offline reading: the census above follows the fall-through path only.
static void dump_expression(uint32_t key, uint64_t res) {
    static const uint32_t keys[] = {0x7812457a, 0xbbd6f228, 0xe819f905};
    void *start, *end;
    size_t i = 0;
    while (i < sizeof(keys) / sizeof(keys[0]) && keys[i] != key)
        i++;
    if (i == sizeof(keys) / sizeof(keys[0]) || !readable(res, 16, &start, &end))
        return;
    size_t n = (uintptr_t)end - res < 0x10000 ? (uintptr_t)end - res : 0x10000;
    char path[64];
    snprintf(path, sizeof(path), "/data/OrbiSkate/expr_%08x.bin", key);
    int32_t fd = sceKernelOpen(path, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0666);
    if (fd < 0)
        return;
    int64_t w = (int64_t)sceKernelWrite(fd, (const void *)res, n);
    sceKernelClose(fd);
    rs_log("OrbiSkate: [+%lu ms] expr dump 0x%08x: 0x%lx bytes from 0x%lx to %s (%ld written)", elapsed_ms(), key,
           (unsigned long)n, (unsigned long)res, path, (long)w);
}

// Travel graph finder (travel.c arms g_trace_on once a travel-loaded level is up): each graph seen for the first time is
// scanned once for the travel_request natives and the matchmaker status natives (any 4-byte offset of its code); a match
// is logged and dumped like above. No per-run lines: the full census lagged the game.
void probe_travel_graphs(void) {
    static const uint64_t natives[] = {0x2402c60, 0x29b6000, 0x29b6030, 0x2e0b480, 0x2e0b4d0, 0x256ac70, 0x256ac90};
    static const char *const names[] = {"travel_request", "travel_request", "travel_request", "mm_busy", "mm_in_progress",
                                        "mm_busy", "mm_in_progress"};
    static int s_dumps;
    for (uint32_t i = 0; i < RS_TRACE_SLOTS; i++) {
        TraceSlot *t = &g_trace[i];
        uint64_t res = t->resource;
        if (!t->key || !res || t->logged)
            continue;
        t->logged = 1;
        uint64_t code = expression_code(res);
        void *start, *end;
        if (!readable(code, 16, &start, &end))
            continue;
        uint64_t n = (uintptr_t)end - code < 0x4000 ? (uintptr_t)end - code : 0x4000;
        char found[160];
        int len = 0, hit = 0;
        found[0] = 0;
        for (uint64_t o = 0; o + 8 <= n && len < (int)sizeof(found) - 40; o += 4) {
            uint64_t q = *(const volatile uint64_t *)(code + o);
            for (size_t k = 0; k < sizeof(natives) / sizeof(natives[0]); k++)
                if (q == g_base + natives[k] - 0x400000) {
                    len += snprintf(found + len, sizeof(found) - len, " %s@%lu", names[k], (unsigned long)o);
                    hit |= k < 3 ? 1 : 2;
                }
        }
        if (!hit)
            continue;
        rs_log("OrbiSkate: [+%lu ms] travel graph 0x%08x res 0x%lx layout %lu %lu %lu %lu:%s", elapsed_ms(), t->key,
               (unsigned long)res, (unsigned long)stall_u32(res + 0x20), (unsigned long)stall_u32(res + 0x24),
               (unsigned long)stall_u32(res + 0x28), (unsigned long)stall_u32(res + 0x2c), found);
        if ((hit & 1) && s_dumps < 6) {
            s_dumps++;
            char path[64];
            snprintf(path, sizeof(path), "/data/OrbiSkate/expr_%08x.bin", t->key);
            uint64_t m = (uintptr_t)end - res < 0x10000 ? (uintptr_t)end - res : 0x10000;
            int32_t fd = sceKernelOpen(path, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0666);
            if (fd >= 0) {
                sceKernelWrite(fd, (const void *)res, m);
                sceKernelClose(fd);
                rs_log("OrbiSkate: travel graph 0x%08x dumped to %s", t->key, path);
            }
        }
    }
}

void probe_expressions(void) {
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
        dump_expression(t->key, res);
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

