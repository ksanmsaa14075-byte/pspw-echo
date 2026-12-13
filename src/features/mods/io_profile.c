// SPDX-License-Identifier: GPL-3.0-or-later
//
// Load-time I/O profile (cfg io_profile, observe-only; notes/re/mods_io_profile.md). The game reads its data through two
// imports: sceKernelAioSubmitReadCommands (the AsyncExecutor, one command per call) and sceKernelPread. Both GOT slots
// are pointed at counters that pass through. Each request is put on its file (st_dev, st_ino by fstat): /data (the
// patch and the mods' files) or the game's own package. Every 2 s with reads, one line of MB per side; when a level is
// in (g_world_ready), the load's totals and its most-read files, by size, to match against the patch listing.

#include "core/common.h"
#include "features/mods/io_profile.h"
#include "runtime/client_tick.h"

#define IO_FILES 512
#define IO_TOP 12
#define IO_WINDOW_US 2000000ull
#define IO_LINES 1500

typedef struct {
    uint64_t offset, nbyte;
    void *buf, *result;
    int32_t fd;
} AioRead; // SceKernelAioRWRequest, as sub_4F5C150 fills it

typedef struct {
    uint64_t dev, ino, size, bytes, reqs;
} IoFile;

typedef int (*aio_fn)(AioRead *req, int count, int prio, void *ids);
typedef int64_t (*pread_fn)(int fd, void *buf, size_t n, int64_t off);
static aio_fn g_orig_aio;
static pread_fn g_orig_pread;
static uint64_t g_data_dev = ~0ull;
static volatile int g_lock;
static IoFile g_files[IO_FILES];
static volatile uint64_t g_win_start, g_win[2], g_win_reqs[2], g_total[2], g_total_reqs[2], g_pread_us, g_first_us,
    g_last_us;
static volatile unsigned g_lines;

static void lock(void) {
    while (__sync_lock_test_and_set(&g_lock, 1))
        ;
}
static void unlock(void) { __sync_lock_release(&g_lock); }

static void count(int fd, uint64_t n) {
    OrbisKernelStat st;
    if (!n || sceKernelFstat(fd, &st) != 0)
        return;
    int side = (uint64_t)st.st_dev == g_data_dev;
    uint64_t now = sceKernelGetProcessTime();
    __sync_fetch_and_add(&g_win[side], n);
    __sync_fetch_and_add(&g_win_reqs[side], 1);
    __sync_fetch_and_add(&g_total[side], n);
    __sync_fetch_and_add(&g_total_reqs[side], 1);
    lock();
    if (!g_first_us)
        g_first_us = now;
    g_last_us = now;
    for (unsigned i = (unsigned)(st.st_ino * 2654435761u) % IO_FILES, k = 0; k < IO_FILES; k++, i = (i + 1) % IO_FILES) {
        IoFile *f = &g_files[i];
        if (f->reqs && (f->dev != (uint64_t)st.st_dev || f->ino != (uint64_t)st.st_ino))
            continue;
        f->dev = st.st_dev, f->ino = st.st_ino, f->size = st.st_size;
        f->bytes += n, f->reqs++;
        break;
    } // ponytail: a full table drops new files, fine for one load's few hundred
    uint64_t start = g_win_start;
    if (!start)
        g_win_start = now;
    int roll = start && now - start >= IO_WINDOW_US;
    uint64_t w[2] = {g_win[0], g_win[1]}, r[2] = {g_win_reqs[0], g_win_reqs[1]};
    if (roll) {
        g_win_start = now;
        g_win[0] = g_win[1] = g_win_reqs[0] = g_win_reqs[1] = 0;
    }
    unlock();
    if (roll && g_lines++ < IO_LINES)
        rs_log("OrbiSkate: [+%lu ms] io: last %lu ms: game %lu MB in %lu reads, /data %lu MB in %lu reads", elapsed_ms(),
               (unsigned long)((now - start) / 1000), (unsigned long)(w[0] >> 20), (unsigned long)r[0],
               (unsigned long)(w[1] >> 20), (unsigned long)r[1]);
}

static int aio_hook(AioRead *req, int n, int prio, void *ids) {
    for (int i = 0; req && i < n; i++)
        count(req[i].fd, req[i].nbyte);
    return g_orig_aio(req, n, prio, ids);
}

static int64_t pread_hook(int fd, void *buf, size_t n, int64_t off) {
    uint64_t t = sceKernelGetProcessTime();
    int64_t got = g_orig_pread(fd, buf, n, off);
    __sync_fetch_and_add(&g_pread_us, sceKernelGetProcessTime() - t);
    if (got > 0)
        count(fd, (uint64_t)got);
    return got;
}

void hook_io_profile(void) {
    OrbisKernelStat st;
    if (!cfg_enabled("io_profile"))
        return;
    if (sceKernelStat("/data", &st) == 0)
        g_data_dev = st.st_dev;
    int a = hook_got_import("io_profile_aio", "io_profile", "kernel_aio_submit_read_plt", (void *)aio_hook, (void **)&g_orig_aio);
    int p = hook_got_import("io_profile_pread", "io_profile", "kernel_pread_plt", (void *)pread_hook, (void **)&g_orig_pread);
    rs_log("OrbiSkate: io_profile: aio %s, pread %s, /data dev 0x%lx", a ? "hooked" : "NOT hooked",
           p ? "hooked" : "NOT hooked", (unsigned long)g_data_dev);
}

// Client tick: a load starts when the world stops being ready, ends when it is ready again.
void io_profile_tick(void) {
    static int ready = 1;
    if (!g_orig_aio && !g_orig_pread)
        return;
    if (g_world_ready == ready)
        return;
    ready = g_world_ready;
    lock();
    static IoFile files[IO_FILES]; // client tick only
    memcpy(files, (const void *)g_files, sizeof(files));
    uint64_t total[2] = {g_total[0], g_total[1]}, reqs[2] = {g_total_reqs[0], g_total_reqs[1]};
    uint64_t span = g_last_us - g_first_us, pread_us = g_pread_us;
    memset((void *)g_files, 0, sizeof(g_files));
    g_total[0] = g_total[1] = g_total_reqs[0] = g_total_reqs[1] = g_pread_us = g_first_us = g_last_us = 0;
    unlock();
    if (!ready) // the load starts: what came before is in-level streaming, dropped
        return;
    rs_log("OrbiSkate: [+%lu ms] io: level load read game %lu MB in %lu reads, /data %lu MB in %lu reads, over %lu ms "
           "(pread blocked %lu ms)",
           elapsed_ms(), (unsigned long)(total[0] >> 20), (unsigned long)reqs[0], (unsigned long)(total[1] >> 20),
           (unsigned long)reqs[1], (unsigned long)(span / 1000), (unsigned long)(pread_us / 1000));
    for (int t = 0; t < IO_TOP; t++) {
        int best = -1;
        for (int i = 0; i < IO_FILES; i++)
            if (files[i].bytes && (best < 0 || files[i].bytes > files[best].bytes))
                best = i;
        if (best < 0)
            break;
        IoFile *f = &files[best];
        rs_log("OrbiSkate:   io: %s file of %lu bytes (ino %lu): %lu MB in %lu reads", f->dev == g_data_dev ? "/data" : "game",
               (unsigned long)f->size, (unsigned long)f->ino, (unsigned long)(f->bytes >> 20), (unsigned long)f->reqs);
        f->bytes = 0;
    }
}
