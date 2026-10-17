// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

volatile int g_menu_hook_installed, g_exec_hook_installed;
volatile unsigned long g_menu_calls, g_exec_calls;
volatile size_t g_menu_graph_count;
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

void hook_menu_expression(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r12; push rbx; cmp byte [rdi+0x28],0  (15 bytes, no RIP use)
    static const uint8_t displaced[15] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56,
                                          0x41, 0x54, 0x53, 0x80, 0x7f, 0x28, 0x00};
    install_logging_hook("hook_menu", "menu_expression", &g_menu_detour, (void *)menu_expression_hook,
                         displaced, sizeof(displaced), &g_menu_hook_installed);
}

// session_fail_bam=1, ReSkate's menu_entry_hook (inventory #6, notes/re/runtime_menu_session_failure.md): on the splash, the
// Flow_Splash OnBegin graph that shows ID_SESSION_JOIN_FAIL (40-byte header at [graph+0x38]+0x10, seen through
// rs_menu_expression_execute in run 413) is not run; the client tick requests DingoLevel_Root + BAM_LevelRoot instead.
volatile int g_on_splash, g_session_fail_seen;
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

void hook_menu_execute(void) {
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
