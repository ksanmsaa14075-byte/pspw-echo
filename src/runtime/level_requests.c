// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

typedef void (*local_level_request_fn)(uint64_t, void *, void *, uint32_t);
typedef void *(*string_assign_fn)(void *, const char *, uint32_t);
typedef void (*level_description_destroy_fn)(void *);


int ieq(const char *a, const char *b) {
    for (; *a && *b; a++, b++)
        if ((*a | 0x20) != (*b | 0x20)) // ASCII letters, '/' and '_' only in these names
            return 0;
    return *a == *b;
}


// Logs a LevelDescription: raw 0x30 bytes, its four strings and its attribute array (key/value pairs).
void log_description(uint64_t d) {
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

// Asks the game to load DingoLevel_Root + `lm_path` (NULL: Root alone) at `lm_start` (NULL: the level's default), as
// ReSkate's submit_local(). A custom map is not in the game's registry: as ReSkate (registered_request, manifest-only
// lm_level), its name goes as the mod wrote it, and the root's OnDemandBundles (the merged description) finds its
// bundle. Returns 1 if the request was made.
int request_level(uint64_t client, const char *lm_path, const char *lm_start) {
    uint64_t slot = 0;
    if (!read_u64(*(const volatile uint64_t *)client + ADDR_CLIENT_VTABLE_LEVEL_REQUEST, &slot) ||
        slot != g_base + find_site("local_level_request")->offset) {
        rs_log("OrbiSkate: level_request: client vtable +0x%x = 0x%lx, not rs_local_level_request, nothing requested",
               ADDR_CLIENT_VTABLE_LEVEL_REQUEST, (unsigned long)slot);
        return 0;
    }
    static int s_listed;
    if (!s_listed++)
        rs_log("OrbiSkate: level registry:");
    int lm_none = !lm_path;
    uint64_t root = find_level(RS_ROOT_LEVEL, s_listed == 1), bam = lm_none ? 0 : find_level(lm_path, 0);
    uint64_t root_name = 0, bam_name = 0;
    if (!lm_none && !bam && lm_start) {
        bam_name = (uint64_t)lm_path; // a custom map: only its manifest knows it
        rs_log("OrbiSkate: level_request: '%s' not in the registry, requested as a custom map at '%s'", lm_path, lm_start);
    }
    if (!root || !read_u64(root + ADDR_LEVEL_META_NAME, &root_name) ||
        (!lm_none && !bam_name && (!bam || !read_u64(bam + ADDR_LEVEL_META_NAME, &bam_name)))) {
        rs_log("OrbiSkate: level_request: root 0x%lx / lm_level '%s' 0x%lx not registered, nothing requested",
               (unsigned long)root, lm_none ? "none" : lm_path, (unsigned long)bam);
        return 0;
    }
    uint8_t flag = *(const volatile uint8_t *)(root + ADDR_LEVEL_META_FLAG);
    // LevelDescription, init inlined on PS4 (sentinels), strings set with the game's own assign, as submit_local().
    uint64_t desc[6] = {g_base + ADDR_EMPTY_ARRAY, g_base + ADDR_EMPTY_STRING, g_base + ADDR_EMPTY_STRING,
                        g_base + ADDR_EMPTY_STRING, g_base + ADDR_EMPTY_STRING, 0};
    string_assign_fn assign = (string_assign_fn)(g_base + find_site("string_assign")->offset);
    assign(&desc[2], (const char *)root_name, (uint32_t)strlen((const char *)root_name)); // +0x10 asset
    if (!lm_none)
        assign(&desc[4], (const char *)bam_name, (uint32_t)strlen((const char *)bam_name)); // +0x20 lm_level
    if (!lm_none && lm_start && *lm_start)
        assign(&desc[3], lm_start, (uint32_t)strlen(lm_start)); // +0x18 lm_start
    ((uint8_t *)desc)[0x2c] = flag;
    rs_log("OrbiSkate: [+%lu ms] level_request: %s + %s, flag %u, calling rs_local_level_request(0x%lx)", elapsed_ms(),
           (const char *)root_name, lm_none ? "(no lm_level)" : (const char *)bam_name, flag, (unsigned long)client);
    ((local_level_request_fn)(g_base + find_site("local_level_request")->offset))(client, desc, NULL, 0);
    ((level_description_destroy_fn)(g_base + find_site("level_description_destroy")->offset))(desc);
    rs_log("OrbiSkate: [+%lu ms] level_request: returned", elapsed_ms());
    return 1;
}

// Test A: Root + BAM_LevelRoot (lm_level= in config.ini), as ReSkate's queue_menu_bam().
void request_menu_bam(uint64_t client) {
    request_level(client, strcmp(g_lm_level, "none") == 0  ? NULL
                          : strcmp(g_lm_level, "bam") == 0 ? RS_BAM_LEVEL
                                                           : g_lm_level,
                  NULL);
}

// Test B (request_baseline=1): after our level change the client sits in state 9, spawn phase 3, baseline byte 75 = 1,
// and the server counts its connection as already served (run 426). Send the "ready for baseline" request 0x374c6ead
// once, built as rs_client_ghost_request_baseline does (without its two other calls), so the server answers with
// 0x29a75d1a, whose final batch clears byte 75 (notes/re/runtime_client_tick.md, "Baseline handshake").
typedef void (*send_message_fn)(uint64_t, void *);

void request_baseline(uint64_t client) {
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

void hook_local_level_request(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; push rax  (14 bytes, no RIP use)
    static const uint8_t displaced[14] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50};
    install_logging_hook("hook_level_request", "local_level_request", &g_request_detour, (void *)local_level_request_hook,
                         displaced, sizeof(displaced), &g_request_hook_installed);
}
