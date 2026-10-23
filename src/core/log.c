// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#include <orbis/_types/user.h>
#include <sched.h>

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

// Plugin start: the log of the previous run is deleted, so the file holds one run.
void rs_log_reset(void) { sceKernelUnlink(RS_LOG_FILE); }

// Plugin threads used to inherit the creator's priority (the game's main thread, FIFO): the save thread's CPU-heavy
// catalog parse at boot then froze the game for good, about one start in two. The lowest priority starved the save
// thread instead (the game waits for the loaded save on its splash screen): normal priority, and the long SQLite work
// pauses on its own (save_db.c open_db).
int rs_thread_start(void *(*fn)(void *), void *arg, unsigned long stack, const char *name) {
    OrbisPthread th;
    OrbisPthreadAttr attr;
    struct sched_param param;
    memset(&param, 0, sizeof(param));
    param.sched_priority = ORBIS_KERNEL_PRIO_FIFO_NORMAL;
    scePthreadAttrInit(&attr);
    scePthreadAttrSetstacksize(&attr, stack);
    scePthreadAttrSetinheritsched(&attr, ORBIS_PTHREAD_EXPLICIT_SCHED);
    scePthreadAttrSetschedparam(&attr, (void *)&param); // libkernel.h declares struct sched_param in prototype scope
    if (scePthreadCreate(&th, &attr, fn, arg, name) != 0)
        return 0;
    rs_log("OrbiSkate: thread '%s' = 0x%lx", name, (unsigned long)th); // to match the thread of a crash line
    scePthreadDetach(th);
    return 1;
}
