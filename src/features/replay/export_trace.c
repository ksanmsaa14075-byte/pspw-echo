// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// trace_export=1: follow the game's native replay video export at the file level (notes/re/replay_video_export.md).
// The commerce/catalogue layer writes through the engine VFS, which ends in the game's sceKernel* imports; the movie
// encoder may use stdio. Both layers are observed: the hooks only record into a lock-free ring (no logging, no other
// calls, safe on any game thread) and the client tick prints what it drained. Read-only: every hook forwards.
//
// A write-mode open, every write, close, unlink and rename are recorded; read-only opens only when the path looks like
// media or catalogue content. That keeps normal streaming out of the log while showing the export's own files.

#if defined(ADDR_MEDIA_CATALOG_VFS)

#define TR_PATH 128
#define TR_EVENTS 256
#define TR_LINES 400     // printed lines per session, so a stuck loop cannot fill the card
#define TR_FDS 24        // fds tracked at once (tick thread only)
#define TR_FILES 16      // FILE* tracked at once (tick thread only)

enum { TR_OPEN = 1, TR_CLOSE, TR_WRITE, TR_UNLINK, TR_RENAME, TR_FOPEN, TR_FWRITE, TR_FCLOSE };

typedef struct {
    volatile uint32_t seq; // 0 while being written, event index + 1 when complete
    uint32_t kind;
    int64_t fd;   // fd, or FILE* for the stdio events
    int64_t arg;  // flags, result, or byte count
    char path[TR_PATH];
    char path2[TR_PATH];
} TrEvent;

static TrEvent g_ring[TR_EVENTS];
static volatile uint32_t g_head; // written by the hooks
static uint32_t g_done;          // read/advanced by the tick thread
static uint32_t g_dropped, g_lines;

typedef struct {
    int used;
    int32_t fd;
    uint64_t bytes;
    uint32_t calls;
    char path[TR_PATH];
} TrFd;

typedef struct {
    int used;
    uint64_t file;
    uint64_t bytes;
    uint32_t calls;
    char path[TR_PATH];
} TrFile;

static TrFd g_fds[TR_FDS];
static TrFile g_files[TR_FILES];

// Fds opened for writing, seen by the hooks: only those get their writes and close recorded, so the ring is not
// flooded by the streaming reads. One fd is open once, so the only race is two threads taking the last free slot.
#define TR_TRACKED 64
static int32_t g_tracked[TR_TRACKED];

static void track_add(int32_t fd) {
    for (size_t i = 0; i < TR_TRACKED; i++) {
        int32_t expect = -1;
        if (__atomic_compare_exchange_n(&g_tracked[i], &expect, fd, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return;
    }
}

static int track_take(int32_t fd) {
    for (size_t i = 0; i < TR_TRACKED; i++) {
        int32_t expect = fd;
        if (__atomic_load_n(&g_tracked[i], __ATOMIC_ACQUIRE) == fd &&
            __atomic_compare_exchange_n(&g_tracked[i], &expect, -1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return 1;
    }
    return 0;
}

static int track_has(int32_t fd) {
    for (size_t i = 0; i < TR_TRACKED; i++)
        if (__atomic_load_n(&g_tracked[i], __ATOMIC_ACQUIRE) == fd)
            return 1;
    return 0;
}

// The same for the stdio layer: a FILE* opened for writing keeps its fwrite and fclose.
static uint64_t g_tracked_files[TR_FILES];

static void track_file_add(uint64_t file) {
    for (size_t i = 0; i < TR_FILES; i++) {
        uint64_t expect = 0;
        if (__atomic_compare_exchange_n(&g_tracked_files[i], &expect, file, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return;
    }
}

static int track_file_take(uint64_t file) {
    for (size_t i = 0; i < TR_FILES; i++) {
        uint64_t expect = file;
        if (__atomic_load_n(&g_tracked_files[i], __ATOMIC_ACQUIRE) == file &&
            __atomic_compare_exchange_n(&g_tracked_files[i], &expect, 0, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return 1;
    }
    return 0;
}

static int track_file_has(uint64_t file) {
    for (size_t i = 0; i < TR_FILES; i++)
        if (__atomic_load_n(&g_tracked_files[i], __ATOMIC_ACQUIRE) == file)
            return 1;
    return 0;
}

// Bounded copy from a game string: a path from the VFS is a valid C string, this only caps the length.
static void tr_copy(char *dst, const char *src, size_t cap) {
    size_t i = 0;
    if (src)
        for (; i + 1 < cap && src[i]; i++)
            dst[i] = src[i];
    dst[i] = '\0';
}

static int tr_has(const char *s, const char *needle) { // ASCII case-insensitive substring
    if (!s || !needle)
        return 0;
    for (; *s; s++) {
        const char *a = s, *b = needle;
        while (*a && *b) {
            char ca = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a;
            char cb = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
            if (ca != cb)
                break;
            a++, b++;
        }
        if (!*b)
            return 1;
    }
    return 0;
}

static int tr_interesting(const char *path) {
    static const char *keys[] = {"video", "movie", "captur", "export", "catalog", "manifest",
                                 "replay", "temp_saved", ".mp4", ".webm", ".avi", ".mkv", ".m4v",
                                 ".jpg", ".png", ".webp", ".bmp", "thumbnail"};
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
        if (tr_has(path, keys[i]))
            return 1;
    return 0;
}

static int tr_write_open(int32_t flags) {
    return (flags & (0x0001 | 0x0002 | RS_O_CREAT | RS_O_TRUNC)) != 0; // O_WRONLY, O_RDWR, O_CREAT, O_TRUNC
}

static void tr_push(uint32_t kind, int64_t fd, int64_t arg, const char *path, const char *path2) {
    uint32_t n = __atomic_fetch_add(&g_head, 1, __ATOMIC_RELAXED);
    TrEvent *e = &g_ring[n % TR_EVENTS];
    __atomic_store_n(&e->seq, 0u, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    e->kind = kind;
    e->fd = fd;
    e->arg = arg;
    tr_copy(e->path, path, TR_PATH);
    tr_copy(e->path2, path2, TR_PATH);
    __atomic_store_n(&e->seq, n + 1, __ATOMIC_RELEASE);
}

// --- the hooks: record and forward, nothing else ---------------------------------------------------------------

typedef int32_t (*open_fn)(const char *, int32_t, uint32_t);
typedef int32_t (*close_fn)(int32_t);
typedef int64_t (*write_fn)(int32_t, const void *, size_t);
typedef int32_t (*unlink_fn)(const char *);
typedef int32_t (*rename_fn)(const char *, const char *);
typedef void *(*fopen_fn)(const char *, const char *);
typedef size_t (*fwrite_fn)(const void *, size_t, size_t, void *);
typedef int32_t (*fclose_fn)(void *);

static open_fn g_orig_open;
static close_fn g_orig_close;
static write_fn g_orig_write;
static unlink_fn g_orig_unlink;
static rename_fn g_orig_rename;
static fopen_fn g_orig_fopen;
static fwrite_fn g_orig_fwrite;
static fclose_fn g_orig_fclose;

static int32_t tr_open(const char *path, int32_t flags, uint32_t mode) {
    int32_t fd = g_orig_open ? g_orig_open(path, flags, mode) : -1;
    if (fd >= 0 && tr_write_open(flags))
        track_add(fd);
    if (path && (tr_write_open(flags) || tr_interesting(path)))
        tr_push(TR_OPEN, fd, flags, path, NULL);
    return fd;
}

static int32_t tr_close(int32_t fd) {
    int tracked = track_take(fd); // before the close frees the number for another file
    int32_t r = g_orig_close ? g_orig_close(fd) : -1;
    if (tracked)
        tr_push(TR_CLOSE, fd, r, NULL, NULL);
    return r;
}

static int64_t tr_write(int32_t fd, const void *buf, size_t n) {
    int64_t r = g_orig_write ? g_orig_write(fd, buf, n) : -1;
    if (r > 0 && track_has(fd))
        tr_push(TR_WRITE, fd, r, NULL, NULL);
    return r;
}

static int32_t tr_unlink(const char *path) {
    int32_t r = g_orig_unlink ? g_orig_unlink(path) : -1;
    if (path && tr_interesting(path))
        tr_push(TR_UNLINK, r, 0, path, NULL);
    return r;
}

static int32_t tr_rename(const char *from, const char *to) {
    int32_t r = g_orig_rename ? g_orig_rename(from, to) : -1;
    if (from && to && (tr_interesting(from) || tr_interesting(to)))
        tr_push(TR_RENAME, r, 0, from, to);
    return r;
}

static void *tr_fopen(const char *path, const char *mode) {
    void *f = g_orig_fopen ? g_orig_fopen(path, mode) : NULL;
    int writing = mode && (mode[0] == 'w' || mode[0] == 'a' || strchr(mode, '+'));
    if (f && writing)
        track_file_add((uint64_t)(uintptr_t)f);
    if (path && (writing || tr_interesting(path)))
        tr_push(TR_FOPEN, (int64_t)(uintptr_t)f, writing, path, mode);
    return f;
}

static size_t tr_fwrite(const void *buf, size_t size, size_t count, void *file) {
    size_t r = g_orig_fwrite ? g_orig_fwrite(buf, size, count, file) : 0;
    if (r && track_file_has((uint64_t)(uintptr_t)file))
        tr_push(TR_FWRITE, (int64_t)(uintptr_t)file, (int64_t)(size * r), NULL, NULL);
    return r;
}

static int32_t tr_fclose(void *file) {
    int32_t r = g_orig_fclose ? g_orig_fclose(file) : -1;
    if (track_file_take((uint64_t)(uintptr_t)file))
        tr_push(TR_FCLOSE, (int64_t)(uintptr_t)file, r, NULL, NULL);
    return r;
}

// --- printed side (client tick) --------------------------------------------------------------------------------

static void tr_log(const char *fmt, ...) {
    char line[400];
    va_list ap;
    if (g_lines > TR_LINES)
        return;
    if (g_lines++ == TR_LINES) {
        rs_log("OrbiSkate: trace_export: line cap %d reached, the rest of the session is not printed", TR_LINES);
        return;
    }
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    rs_log("OrbiSkate: [+%lu ms] trace_export: %s", elapsed_ms(), line);
}

static TrFd *fd_slot(int32_t fd, int create) {
    TrFd *free_slot = NULL;
    for (size_t i = 0; i < TR_FDS; i++) {
        if (g_fds[i].used && g_fds[i].fd == fd)
            return &g_fds[i];
        if (!free_slot && !g_fds[i].used)
            free_slot = &g_fds[i];
    }
    if (!create)
        return NULL;
    TrFd *s = free_slot ? free_slot : &g_fds[0]; // table full: reuse the first slot
    memset(s, 0, sizeof(*s));
    s->used = 1, s->fd = fd;
    return s;
}

static TrFile *file_slot(uint64_t file, int create) {
    TrFile *free_slot = NULL;
    for (size_t i = 0; i < TR_FILES; i++) {
        if (g_files[i].used && g_files[i].file == file)
            return &g_files[i];
        if (!free_slot && !g_files[i].used)
            free_slot = &g_files[i];
    }
    if (!create)
        return NULL;
    TrFile *s = free_slot ? free_slot : &g_files[0];
    memset(s, 0, sizeof(*s));
    s->used = 1, s->file = file;
    return s;
}

static void on_event(const TrEvent *e) {
    switch (e->kind) {
    case TR_OPEN: {
        int32_t fd = (int32_t)e->fd;
        tr_log("open '%s' flags 0x%x -> %d%s", e->path, (unsigned)e->arg, fd, fd < 0 ? " FAILED" : "");
        if (fd >= 0) {
            TrFd *s = fd_slot(fd, 1);
            s->fd = fd, s->bytes = 0, s->calls = 0;
            tr_copy(s->path, e->path, TR_PATH);
        }
        break;
    }
    case TR_CLOSE: {
        TrFd *s = fd_slot((int32_t)e->fd, 0);
        if (!s)
            break;
        if (s->bytes)
            tr_log("close fd %d after %lu bytes in %lu writes to '%s'", s->fd, (unsigned long)s->bytes,
                   (unsigned long)s->calls, s->path);
        s->used = 0;
        break;
    }
    case TR_WRITE: {
        TrFd *s = fd_slot((int32_t)e->fd, 1);
        if (!s->path[0])
            tr_log("write fd %d: %ld bytes (its open was not traced)", (int32_t)e->fd, (long)e->arg);
        s->bytes += (uint64_t)e->arg, s->calls++;
        break;
    }
    case TR_UNLINK:
        tr_log("unlink '%s' -> %d", e->path, (int32_t)e->fd);
        break;
    case TR_RENAME:
        tr_log("rename '%s' -> '%s' = %d", e->path, e->path2, (int32_t)e->fd);
        break;
    case TR_FOPEN: {
        unsigned long f = (unsigned long)e->fd;
        tr_log("fopen '%s' mode '%s' -> 0x%lx%s", e->path, e->path2, f, f ? "" : " FAILED");
        if (f) {
            TrFile *s = file_slot(e->fd, 1);
            s->file = (uint64_t)e->fd, s->bytes = 0, s->calls = 0;
            tr_copy(s->path, e->path, TR_PATH);
        }
        break;
    }
    case TR_FWRITE: {
        TrFile *s = file_slot((uint64_t)e->fd, 0);
        if (!s)
            break;
        s->bytes += (uint64_t)e->arg, s->calls++;
        break;
    }
    case TR_FCLOSE: {
        TrFile *s = file_slot((uint64_t)e->fd, 0);
        if (!s)
            break;
        if (s->bytes)
            tr_log("fclose FILE* 0x%lx after %lu bytes in %lu writes to '%s'", (unsigned long)s->file,
                   (unsigned long)s->bytes, (unsigned long)s->calls, s->path);
        s->used = 0;
        break;
    }
    }
}

// Install time: one import per call (the game's own GOT slot), observe-only.
void hook_export_trace(void) {
    for (size_t i = 0; i < TR_TRACKED; i++)
        g_tracked[i] = -1;
    static const struct {
        const char *site, *name;
        void *hook, **orig;
    } sites[] = {
        {"media_io_open_plt", "open", (void *)tr_open, (void **)&g_orig_open},
        {"media_io_close_plt", "close", (void *)tr_close, (void **)&g_orig_close},
        {"media_io_write_plt", "write", (void *)tr_write, (void **)&g_orig_write},
        {"media_io_unlink_plt", "unlink", (void *)tr_unlink, (void **)&g_orig_unlink},
        {"media_io_rename_plt", "rename", (void *)tr_rename, (void **)&g_orig_rename},
        {"media_io_fopen_plt", "fopen", (void *)tr_fopen, (void **)&g_orig_fopen},
        {"media_io_fwrite_plt", "fwrite", (void *)tr_fwrite, (void **)&g_orig_fwrite},
        {"media_io_fclose_plt", "fclose", (void *)tr_fclose, (void **)&g_orig_fclose},
    };
    for (size_t i = 0; i < sizeof(sites) / sizeof(sites[0]); i++)
        hook_got_import("trace_export", "trace_export", sites[i].site, sites[i].hook, sites[i].orig);
}

// Client tick: drain the ring and print one line per open/close/unlink/rename (writes are summed per fd).
void update_export_trace(void) {
    if (!cfg_enabled("trace_export"))
        return;
    uint32_t head = __atomic_load_n(&g_head, __ATOMIC_ACQUIRE);
    if (g_done == head)
        return;
    if (head - g_done > TR_EVENTS) { // the game outran the tick: only the newest events survive
        g_dropped += head - g_done - TR_EVENTS;
        g_done = head - TR_EVENTS;
    }
    if (g_dropped && g_lines < TR_LINES) {
        tr_log("%lu file events were overwritten before the tick read them", (unsigned long)g_dropped);
        g_dropped = 0;
    }
    while (g_done != head) {
        TrEvent *e = &g_ring[g_done % TR_EVENTS];
        uint32_t want = g_done + 1;
        if (__atomic_load_n(&e->seq, __ATOMIC_ACQUIRE) != want) {
            g_done = head; // overwritten under us
            break;
        }
        TrEvent copy = *e;
        if (__atomic_load_n(&e->seq, __ATOMIC_ACQUIRE) != want) {
            g_done++;
            continue;
        }
        on_event(&copy);
        g_done++;
    }
}

#else
void hook_export_trace(void) {}
void update_export_trace(void) {}
#endif
