// SPDX-License-Identifier: GPL-3.0-or-later
#include "applog.h"
#include "config.h"
#include "util.h"
#include <mutex>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>

namespace applog {
static std::mutex g_m;
#define LOG_DIR DATA_DIR "/launcher"
#define LOG_FILE LOG_DIR "/launcher.log"

void init() {
    util::mkdirs(LOG_DIR);
    struct stat st;
    if (stat(LOG_FILE, &st) == 0 && st.st_size > 256 * 1024)
        remove(LOG_FILE);
    line("launcher " LAUNCHER_VERSION " start");
}

void line(const char *fmt, ...) {
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    std::lock_guard<std::mutex> l(g_m);
    FILE *f = fopen(LOG_FILE, "a");
    if (!f)
        return;
    fprintf(f, "[%lld] %s\n", (long long)time(nullptr), msg);
    fclose(f);
}
} // namespace applog
