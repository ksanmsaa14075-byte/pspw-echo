// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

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

// ucontext_t (FreeBSD amd64): uc_sigmask (16 bytes), then mcontext_t; mc_rbp +72, mc_trapno +128, mc_addr +136,
// mc_err +152, mc_rip +160, mc_rsp +184.
#define RS_UC_MC 16

static void where(const char *what, uint64_t p) {
    if (p >= g_base && p < g_seg_end)
        rs_log("OrbiSkate: crash:   %s 0x%lx = eboot +0x%lx (IDA 0x%lx)", what, (unsigned long)p, (unsigned long)(p - g_base),
               (unsigned long)(p - g_base + 0x400000));
    else
        rs_log("OrbiSkate: crash:   %s 0x%lx (plugin rs_log at 0x%lx)", what, (unsigned long)p, (unsigned long)(uintptr_t)rs_log);
}

static void crash_handler(int sig, siginfo_t *info, void *context) {
    static volatile int entered;
    int slot = 0;
    while (slot < RS_FAULT_COUNT - 1 && RS_FAULT_SIGNALS[slot] != sig)
        slot++;
    if (!__sync_fetch_and_add(&entered, 1)) {
        const uint8_t *mc = (const uint8_t *)context + RS_UC_MC;
        uint64_t rip = *(const uint64_t *)(mc + 160), rsp = *(const uint64_t *)(mc + 184), rbp = *(const uint64_t *)(mc + 72);
        rs_log("OrbiSkate: [+%lu ms] crash: signal %d code %d, fault address 0x%lx, trap %u err 0x%lx, thread 0x%lx", elapsed_ms(),
               sig, info ? info->si_code : -1, (unsigned long)(info ? (uint64_t)info->si_addr : 0), *(const uint32_t *)(mc + 128),
               (unsigned long)*(const uint64_t *)(mc + 152), (unsigned long)scePthreadSelf());
        where("rip", rip);
        static const char *const names[] = {"rdi", "rsi", "rdx", "rcx", "r8", "r9", "rax", "rbx", "rbp",
                                            "r10", "r11", "r12", "r13", "r14", "r15"};
        for (int i = 0; i < 15; i += 5)
            rs_log("OrbiSkate: crash:   %s 0x%lx %s 0x%lx %s 0x%lx %s 0x%lx %s 0x%lx rsp 0x%lx", names[i],
                   (unsigned long)*(const uint64_t *)(mc + 8 + 8 * i), names[i + 1], (unsigned long)*(const uint64_t *)(mc + 16 + 8 * i),
                   names[i + 2], (unsigned long)*(const uint64_t *)(mc + 24 + 8 * i), names[i + 3],
                   (unsigned long)*(const uint64_t *)(mc + 32 + 8 * i), names[i + 4],
                   (unsigned long)*(const uint64_t *)(mc + 40 + 8 * i), (unsigned long)rsp);
        if (readable(rsp, 8, NULL, NULL))
            where("[rsp]", *(const uint64_t *)rsp);
        for (int depth = 0; depth < 16 && rbp && readable(rbp, 16, NULL, NULL); depth++) {
            where("return", ((const uint64_t *)rbp)[1]);
            uint64_t next = ((const uint64_t *)rbp)[0];
            if (next <= rbp)
                break;
            rbp = next;
        }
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
