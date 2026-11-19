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
enum { TR_CAPTURE_START = 20, TR_SCREENSHOT, TR_CAPTURE_SETTINGS, TR_CAPTURE_STOP };

typedef struct {
    volatile uint32_t seq; // 0 while being written, event index + 1 when complete
    uint32_t kind;
    int64_t fd;   // fd, or FILE* for the stdio events
    int64_t arg;  // flags, result, or byte count
    int64_t aux;  // third argument of the capture entry points
    uint64_t frames[6]; // code pointers found on the stack of the hooked game function (TR_CAPTURE_*)
    uint64_t dump[16];  // the capture request message, copied while the hook runs (TR_SCREENSHOT)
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
                                 ".jpg", ".png", ".webp", ".bmp", "thumbnail",
                                 "/LCU/"}; // mods phase 0: does the game read /download0/LCU/layout.toc, or wipe it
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

// --- the export pipeline's own entry points (function hooks) ---------------------------------------------------
// Unlike the import stubs above, these are game functions: the hook is jumped into at the function's first byte, so
// rsp still belongs to the caller and [rsp] is the address the capture component will return to. Recording calls a C
// function, which would clobber every caller-saved register the game function is about to read (sub_1FAA210 takes its
// argument in xmm0 and sub_1FAB4C0 is reached through a thunk that fills xmm0 first), so the naked entry saves the
// argument registers (rdi/rsi/rdx/rcx/r8-r11, xmm0-7) around the call and then jumps to the Detour stub with the
// original rsp and registers. Nothing of the game function's own state is touched: its return value and stack frame
// are exactly as if it had been entered directly.
//
// The stub is published after install_logging_hook returns; that is safe here because these functions only become
// reachable once the capture component exists (sub_1F22450, after plugin load), and the log prints the service slot.

static Detour g_start_detour, g_shot_detour, g_settings_detour, g_stop_detour;
static volatile int g_start_installed, g_shot_installed, g_settings_installed, g_stop_installed;
// Referenced from the trampolines' asm only, so `used` keeps them (and tr_note_call) in the object.
static void *g_start_target __attribute__((used));
static void *g_shot_target __attribute__((used));
static void *g_settings_target __attribute__((used));
static void *g_stop_target __attribute__((used));
static uintptr_t g_start_sp __attribute__((used)); // rsp at entry: [sp] is the caller's return address
static uintptr_t g_shot_sp __attribute__((used));
static uintptr_t g_settings_sp __attribute__((used));
static uintptr_t g_stop_sp __attribute__((used));

// Called with all argument registers already saved. `sp` points at the caller's return address, so scanning upwards
// walks the caller's frame: the first few game-code pointers found there are the call chain that reached the capture.
static void tr_note_call(uint32_t kind, int64_t a1, int64_t a2, int64_t a3, uintptr_t sp)
    __attribute__((used, noinline));
static void tr_note_call(uint32_t kind, int64_t a1, int64_t a2, int64_t a3, uintptr_t sp) {
    uint32_t n = __atomic_fetch_add(&g_head, 1, __ATOMIC_RELAXED);
    TrEvent *e = &g_ring[n % TR_EVENTS];
    size_t k = 0, slots = sizeof(e->frames) / sizeof(e->frames[0]);
    __atomic_store_n(&e->seq, 0u, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    e->kind = kind;
    e->fd = a1;
    e->arg = a2;
    e->aux = a3;
    e->path[0] = e->path2[0] = '\0';
    memset(e->dump, 0, sizeof(e->dump));
    if (kind == TR_SCREENSHOT) {
        // sub_1FAB180 reads its request as msg = **(a2+16), payload offset at msg+16; copying the message here, while the
        // router still owns it, is what a later synthetic video request has to reproduce.
        const void *p = NULL, *msg = NULL;
        if (readable((uintptr_t)a2 + 16, 8, NULL, NULL))
            p = *(const void *const *)(uintptr_t)(a2 + 16);
        if (p && readable((uintptr_t)p, 8, NULL, NULL))
            msg = *(const void *const *)p;
        if (msg && readable((uintptr_t)msg, sizeof(e->dump), NULL, NULL))
            memcpy(e->dump, msg, sizeof(e->dump));
    }
    void *end = NULL;
    if (readable(sp, 8, NULL, &end)) { // one page query, then scan up to the end of that region
        size_t words = ((uintptr_t)end - sp) / 8;
        if (words > 96)
            words = 96;
        for (size_t i = 0; i < words && k < slots; i++) {
            uintptr_t v = ((const uintptr_t *)sp)[i];
            if (v >= g_base && v < g_base + ADDR_TEXT_SIZE)
                e->frames[k++] = v;
        }
    }
    while (k < slots)
        e->frames[k++] = 0;
    __atomic_store_n(&e->seq, n + 1, __ATOMIC_RELEASE);
}

// Saves rdi/rsi/rdx/rcx/r8-r11 and xmm0-7, calls tr_note_call(kind, a1, a2, a3, sp), restores everything and enters
// the Detour stub. The nine pushes leave rsp 16-byte aligned (entry rsp is 8 mod 16) and the 128-byte xmm area keeps
// it that way, so the call is ABI-correct; the pops put rsp back exactly where the game function expects it.
#define TR_ENTRY(sp, target, kind)                                                                                                 \
    "movq %rsp, " sp "(%rip)\n\t"                                                                                                  \
    "pushq %rax\n\tpushq %rcx\n\tpushq %rdx\n\tpushq %rsi\n\t"                                                                      \
    "pushq %rdi\n\tpushq %r8\n\tpushq %r9\n\tpushq %r10\n\tpushq %r11\n\t"                                                          \
    "subq $128, %rsp\n\t"                                                                                                          \
    "movups %xmm0, 0(%rsp)\n\tmovups %xmm1, 16(%rsp)\n\tmovups %xmm2, 32(%rsp)\n\tmovups %xmm3, 48(%rsp)\n\t"                       \
    "movups %xmm4, 64(%rsp)\n\tmovups %xmm5, 80(%rsp)\n\tmovups %xmm6, 96(%rsp)\n\tmovups %xmm7, 112(%rsp)\n\t"                     \
    "movl $" kind ", %edi\n\t"                                                                                                     \
    "movq 160(%rsp), %rsi\n\tmovq 168(%rsp), %rdx\n\tmovq 176(%rsp), %rcx\n\t"                                                     \
    "movq " sp "(%rip), %r8\n\t"                                                                                                   \
    "call tr_note_call\n\t"                                                                                                        \
    "movups 0(%rsp), %xmm0\n\tmovups 16(%rsp), %xmm1\n\tmovups 32(%rsp), %xmm2\n\tmovups 48(%rsp), %xmm3\n\t"                       \
    "movups 64(%rsp), %xmm4\n\tmovups 80(%rsp), %xmm5\n\tmovups 96(%rsp), %xmm6\n\tmovups 112(%rsp), %xmm7\n\t"                     \
    "addq $128, %rsp\n\t"                                                                                                          \
    "popq %r11\n\tpopq %r10\n\tpopq %r9\n\tpopq %r8\n\tpopq %rdi\n\tpopq %rsi\n\tpopq %rdx\n\tpopq %rcx\n\tpopq %rax\n\t"            \
    "jmp *" target "(%rip)"

// Basic asm (no operands): `%` is literal, and the symbols are local to this file.
__attribute__((naked, used)) static void tr_capture_start_entry(void) {
    __asm__ volatile(TR_ENTRY("g_start_sp", "g_start_target", "20"));
}

__attribute__((naked, used)) static void tr_screenshot_entry(void) {
    __asm__ volatile(TR_ENTRY("g_shot_sp", "g_shot_target", "21"));
}

__attribute__((naked, used)) static void tr_settings_entry(void) {
    __asm__ volatile(TR_ENTRY("g_settings_sp", "g_settings_target", "22"));
}

__attribute__((naked, used)) static void tr_stop_entry(void) {
    __asm__ volatile(TR_ENTRY("g_stop_sp", "g_stop_target", "23"));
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
    case TR_CAPTURE_START:
    case TR_SCREENSHOT:
    case TR_CAPTURE_SETTINGS:
    case TR_CAPTURE_STOP: {
        static const char *const names[] = {"dingo capture start", "dingo screenshot", "dingo capture settings",
                                            "dingo capture stop"};
        tr_log("%s a1=0x%lx a2=0x%lx a3=0x%lx", names[e->kind - TR_CAPTURE_START], (unsigned long)e->fd,
               (unsigned long)e->arg, (unsigned long)e->aux);
        char back[200];
        int n = 0;
        back[0] = '\0';
        for (size_t i = 0; i < sizeof(e->frames) / sizeof(e->frames[0]) && e->frames[i]; i++)
            n += snprintf(back + n, sizeof(back) - (size_t)n, "%s0x%lx", i ? " " : "",
                          (unsigned long)e->frames[i]);
        tr_log("  back %s", back);
        if (e->kind == TR_SCREENSHOT && e->dump[0]) {
            char msg[400];
            int m = 0;
            msg[0] = '\0';
            for (size_t i = 0; i < sizeof(e->dump) / sizeof(e->dump[0]); i++)
                m += snprintf(msg + m, sizeof(msg) - (size_t)m, "%s%016lx", i % 4 ? " " : (i ? "\n    " : ""),
                              (unsigned long)e->dump[i]);
            tr_log("  request message:\n    %s", msg);
        }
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

    // The game's own capture component: is it even created on this platform, and does the export reach it?
    uint64_t service = stall_u64(g_base + ADDR_DINGO_CAPTURE_SERVICE);
    rs_log("OrbiSkate: trace_export: dingo capture service 0x%lx%s", (unsigned long)service,
           service ? "" : " (not created)");
    static const uint8_t prologue[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56,
                                         0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x81, 0xec,
                                         0x58, 0x01, 0x00, 0x00}; // sub rsp,0x158
    static const uint8_t settings_prologue[15] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41,
                                                  0x56, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x20};
    static const uint8_t stop_prologue[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56,
                                              0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x81, 0xec,
                                              0x08, 0x01, 0x00, 0x00}; // sub rsp,0x108
    install_logging_hook("trace_export", "dingo_capture_start", &g_start_detour, (void *)tr_capture_start_entry,
                         prologue, sizeof(prologue), &g_start_installed);
    install_logging_hook("trace_export", "dingo_screenshot", &g_shot_detour, (void *)tr_screenshot_entry,
                         prologue, sizeof(prologue), &g_shot_installed);
    // The other two methods of the same component: settings (start/stop options) and stop (retrieve the file).
    install_logging_hook("trace_export", "dingo_capture_settings", &g_settings_detour, (void *)tr_settings_entry,
                         settings_prologue, sizeof(settings_prologue), &g_settings_installed);
    install_logging_hook("trace_export", "dingo_capture_stop", &g_stop_detour, (void *)tr_stop_entry, stop_prologue,
                         sizeof(stop_prologue), &g_stop_installed);
    if (g_start_installed)
        g_start_target = g_start_detour.StubPtr; // published here: nothing can call these before the component exists
    if (g_shot_installed)
        g_shot_target = g_shot_detour.StubPtr;
    if (g_settings_installed)
        g_settings_target = g_settings_detour.StubPtr;
    if (g_stop_installed)
        g_stop_target = g_stop_detour.StubPtr;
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
