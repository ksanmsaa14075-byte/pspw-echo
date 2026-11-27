// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/render/stream_node_probe.h"

#include <signal.h>

// crash_log=1: the klog server is a GoldHEN setting, so a crash (CE-34878) left nothing in our log. On a fault signal the
// handler logs the fault, the registers and a frame-pointer walk, restores the previous action and returns: the
// instruction faults again and the process dies as before (or the game's own handler runs). FreeBSD ABI (the PS4 kernel):
// the toolchain's bits/signal.h has Linux values, so the signal numbers and SA_SIGINFO are written here. The game may
// install its own handlers after us: crash_watch() (client tick maintenance) re-installs ours in front of them.
#define RS_SA_SIGINFO 0x40
static const int RS_FAULT_SIGNALS[] = {4, 8, 10, 11}; // SIGILL, SIGFPE, SIGBUS, SIGSEGV
#define RS_FAULT_COUNT (int)(sizeof(RS_FAULT_SIGNALS) / sizeof(RS_FAULT_SIGNALS[0]))
_Static_assert(sizeof(sigset_t) == 16 && sizeof(struct sigaction) == 32, "FreeBSD struct sigaction");
static struct sigaction g_previous[RS_FAULT_COUNT];

// ucontext_t on PS4: the FreeBSD amd64 mcontext_t starts at +0x40 (raw context of the run of 2026-10-23: trapno 12 with
// fs 0x13 / gs 0x1b at word 24, fault address 0 at 25, err 6 at 27, then rip, cs 0x43, rflags, rsp, ss 0x3b). As u64
// words from there: rdi [1], rsi [2], rdx [3], rax [7], rbx [8], rbp [9], rip [20], rsp [23].
#define RS_UC_MC 0x40

// "e+0x…" = eboot offset (IDA = offset + 0x400000), "p+0x…" = offset from rs_log in the plugin, else the raw address.
static int where(char *out, size_t n, uint64_t p) {
    if (p >= g_base && p < g_seg_end)
        return snprintf(out, n, " e+0x%lx", (unsigned long)(p - g_base));
    uint64_t plugin = (uint64_t)(uintptr_t)rs_log;
    if (p - plugin + 0x100000 < 0x200000)
        return snprintf(out, n, " p%+ld", (long)(p - plugin));
    return snprintf(out, n, " 0x%lx", (unsigned long)p);
}

// Walk a frame-pointer chain from rbp, appending each return address with where(). Shared by the crash dump and the
// hang probe. Stops at a non-ascending rbp or an unreadable frame.
static int walk_frames(char *out, size_t cap, int n, uint64_t rbp) {
    for (int depth = 0; depth < 16 && rbp && n < (int)cap - 24 && readable(rbp, 16, NULL, NULL); depth++) {
        n += where(out + n, cap - n, ((const uint64_t *)rbp)[1]);
        uint64_t next = ((const uint64_t *)rbp)[0];
        if (next <= rbp)
            break;
        rbp = next;
    }
    return n;
}

// Bo2_Grind (t22, notes/re/render_object_watch.md): rdi sits in an array of 0x60-byte records, a LinearTransform (rows
// right, up, forward with w 0, translation with w 1.0f) then a box (min, max, w 0). A record at p has that w pattern.
static int transform_record(uintptr_t p) {
    static const uint32_t w[6] = {0, 0, 0, 0x3f800000, 0, 0};
    if (!readable(p, 0x60, NULL, NULL))
        return 0;
    for (int i = 0; i < 6; i++)
        if (((const uint32_t *)p)[i * 4 + 3] != w[i])
            return 0;
    return 1;
}

// The run of such records through rdi (stride 0x60, at most 0x4000 each way): where it starts and ends tells an
// overflow (the run starts below the object's block) from a block handed out twice, and the bytes before the run are
// its block's allocator header.
static void transform_run(uintptr_t rdi) {
    uintptr_t lo = rdi, hi = rdi;
    if (!transform_record(rdi))
        return;
    for (int i = 0; i < 0x4000 && lo >= 0x60 && transform_record(lo - 0x60); i++)
        lo -= 0x60;
    for (int i = 0; i < 0x4000 && transform_record(hi + 0x60); i++)
        hi += 0x60;
    rs_log("OrbiSkate: crash: 0x60-byte transform records from 0x%lx to 0x%lx: %lu, rdi is record %lu",
           (unsigned long)lo, (unsigned long)(hi + 0x60), (unsigned long)((hi - lo) / 0x60 + 1),
           (unsigned long)((rdi - lo) / 0x60));
    dump_bytes("before the first record", lo - 0x40, 0x40);
    dump_bytes("after the last record", hi + 0x60, 0x40);
}

#if defined(ADDR_HANG_WATCHDOG_TRAP) && defined(ADDR_THREAD_NAME_TABLE)
// hang_probe (cfg hang_probe, off by default). When the game's hang watchdog traps it has already picked the hung
// thread, but its own dump shows rs_hang_report, not where that thread waits. If armed, hang_suspect signals the still
// parked suspect so this handler runs ON it and logs its live backtrace — the real hang site, for whichever thread hung
// (GameSimulationLoop, Job0, …). Read-only: it only walks and logs. Runs from the crash path; the process dies next.
#define RS_SIGUSR1 30 // FreeBSD (the toolchain header's bits/signal.h has the Linux 10); cf. RS_FAULT_SIGNALS
static volatile const char *g_hang_name = "?"; // the name of the thread the next SIGUSR1 captures

static void hang_probe_handler(int sig, siginfo_t *info, void *context) {
    (void)sig, (void)info;
    const uint64_t *mc = (const uint64_t *)((const uint8_t *)context + RS_UC_MC);
    static char line[480];
    int n = snprintf(line, sizeof(line), "hang backtrace: thread 0x%lx '%.32s' rip", (unsigned long)scePthreadSelf(),
                     (const char *)g_hang_name);
    n += where(line + n, sizeof(line) - n, mc[20]);
    n += snprintf(line + n, sizeof(line) - n, " rsp 0x%lx | calls", (unsigned long)mc[23]);
    n = walk_frames(line, sizeof(line), n, mc[9]);
    rs_log("OrbiSkate: [+%lu ms] %s", elapsed_ms(), line);
}

// Signal one parked thread to dump its own live backtrace. Serialised by the usleep, since g_hang_name and the handler's
// static line buffer are reused: only one capture may run at a time.
static void hang_probe_one(uint64_t pthread, const char *name) {
    if (!pthread)
        return;
    g_hang_name = name && *name ? name : "?";
    pthread_kill((pthread_t)(uintptr_t)pthread, RS_SIGUSR1);
    sceKernelUsleep(150000); // let its handler log before the next signal and before the process dies
}

// Dump the still-parked suspect, then every other named game thread. The meshStream deadlock parks the suspect waiting
// on the render lock; only the lock holder (a different thread) names the site that never releases it, so walk the
// game's thread table and capture all of them. Called from the crash path with the suspect's pthread.
static void hang_probe_capture(uint64_t suspect_pt) {
    if (!cfg_enabled("hang_probe")) // read live: `set hang_probe 1` arms it without a reboot
        return;
    struct sigaction ours; // the trap already fired, so taking SIGUSR1 over now is harmless
    memset(&ours, 0, sizeof(ours));
    ours.__sa_handler.__sa_sigaction = hang_probe_handler;
    ours.sa_flags = RS_SA_SIGINFO;
    sigaction(RS_SIGUSR1, &ours, NULL);
    hang_probe_one(suspect_pt, "(suspect)");
    const uint64_t self = (uint64_t)scePthreadSelf();
    const uint8_t *t = (const uint8_t *)(g_base + ADDR_THREAD_NAME_TABLE);
    for (int i = 0; i < 128; i++, t += 0xc0) {
        uint64_t id = *(const uint64_t *)t, pt = *(const uint64_t *)(t + 8);
        if (!id || !pt || pt == suspect_pt || pt == self)
            continue;
        hang_probe_one(pt, (const char *)t + 0x54);
    }
}

void hang_probe_start(void) {
    if (cfg_enabled("hang_probe"))
        rs_log("OrbiSkate: hang_probe: armed (will dump every thread's backtrace at the watchdog trap)");
}

// The game's hang report (notes/re/hang_watchdog.md) ends by writing 0xBAD57411 to address 0. Its frame keeps the
// suspect thread id (fourth argument, "Hang.SuspectThreadId") at rbp-0x108; the game's thread table names that thread.
static void hang_suspect(uint64_t rip, uint64_t rbp) {
    static const uint8_t trap[11] = {0xc7, 0x04, 0x25, 0, 0, 0, 0, 0x11, 0x74, 0xd5, 0xba};
    if (rip != g_base + ADDR_HANG_WATCHDOG_TRAP || memcmp((const void *)rip, trap, sizeof(trap)) ||
        !readable(rbp - 0x108, 8, NULL, NULL))
        return;
    uint64_t id = *(const uint64_t *)(rbp - 0x108);
    const uint8_t *t = (const uint8_t *)(g_base + ADDR_THREAD_NAME_TABLE);
    for (int i = 0; i < 128; i++, t += 0xc0)
        if (*(const uint64_t *)t == id) {
            uint64_t pt = *(const uint64_t *)(t + 8);
            rs_log("OrbiSkate: crash: hang watchdog, suspect thread 0x%lx '%.32s' (pthread 0x%lx)", (unsigned long)id,
                   (const char *)t + 0x54, (unsigned long)pt);
            hang_probe_capture(pt);
            stream_probe_dump(); // names the texture node reprocessed without end, if stream_probe is armed
            return;
        }
    rs_log("OrbiSkate: crash: hang watchdog, suspect thread 0x%lx (not in the game's thread table)", (unsigned long)id);
    stream_probe_dump();
}
#else
void hang_probe_start(void) {}
#endif

// Everything goes out in one rs_log line: run of 2026-10-23, only the first of several lines reached the file.
static void crash_handler(int sig, siginfo_t *info, void *context) {
    static volatile int entered;
    int slot = 0;
    while (slot < RS_FAULT_COUNT - 1 && RS_FAULT_SIGNALS[slot] != sig)
        slot++;
    if (!__sync_fetch_and_add(&entered, 1)) {
        const uint64_t *mc = (const uint64_t *)((const uint8_t *)context + RS_UC_MC);
        uint64_t rip = mc[20], rsp = mc[23], rbp = mc[9];
        static char line[480];
        int n = snprintf(line, sizeof(line), "crash: signal %d code %d addr 0x%lx thread 0x%lx rip",
                         sig, info ? info->si_code : -1, (unsigned long)(info ? (uint64_t)info->si_addr : 0),
                         (unsigned long)scePthreadSelf());
        n += where(line + n, sizeof(line) - n, rip);
        n += snprintf(line + n, sizeof(line) - n, " rdi 0x%lx rsi 0x%lx rdx 0x%lx rax 0x%lx rbx 0x%lx rsp 0x%lx | calls",
                      (unsigned long)mc[1], (unsigned long)mc[2], (unsigned long)mc[3], (unsigned long)mc[7],
                      (unsigned long)mc[8], (unsigned long)rsp);
        n = walk_frames(line, sizeof(line), n, rbp);
        // The decoded line first: a second fault in this handler (or an async teardown) can cut the output short, and
        // rs_log flushes per line, so the most useful line must come first. The FreeBSD mcontext layout (+0x40) is
        // validated on several console crashes; the raw context dump that confirmed it is no longer needed.
        rs_log("OrbiSkate: [+%lu ms] %s", elapsed_ms(), line);
#if defined(ADDR_HANG_WATCHDOG_TRAP) && defined(ADDR_THREAD_NAME_TABLE)
        hang_suspect(rip, mc[9]);
#endif
        // The memory around rdi (the object the faulting code works on), after the main line so that one is out first.
        // Bo2_Grind (notes/re/render_object_watch.md): the object's first qword is a transform of the map; the bytes
        // around it tell an overflow from below (the same data before it) from a reused block.
        static const char *const labels[] = {"rdi -0x100", "rdi -0x80", "rdi", "rdi +0x80"};
        for (int i = 0; i < 4 && mc[1] >= 0x100; i++)
            dump_bytes(labels[i], mc[1] - 0x100 + 0x80 * i, 0x80);
        transform_run(mc[1]);
    }
    // A second fault (a handler of the game that calls back into ours, or a fault in here): default action.
    struct sigaction fallback;
    memset(&fallback, 0, sizeof(fallback));
    fallback.sa_handler = SIG_DFL;
    sigaction(sig, entered > 1 ? &fallback : &g_previous[slot], NULL);
}

void crash_watch(void) {
    static int logged;
    if (!cfg_enabled("crash_log"))
        return;
    for (int i = 0; i < RS_FAULT_COUNT; i++) {
        struct sigaction now;
        if (sigaction(RS_FAULT_SIGNALS[i], NULL, &now) || now.__sa_handler.__sa_sigaction == crash_handler)
            continue;
        struct sigaction ours;
        memset(&ours, 0, sizeof(ours));
        ours.__sa_handler.__sa_sigaction = crash_handler; // the header's sa_sigaction macro names a missing member
        ours.sa_flags = RS_SA_SIGINFO;
        int rc = sigaction(RS_FAULT_SIGNALS[i], &ours, &g_previous[i]);
        if (logged++ < 12)
            rs_log("OrbiSkate: crash: handler for signal %d %s (previous 0x%lx)", RS_FAULT_SIGNALS[i], rc ? "NOT installed" : "installed",
                   (unsigned long)(uintptr_t)now.sa_handler);
    }
}
