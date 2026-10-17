// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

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
