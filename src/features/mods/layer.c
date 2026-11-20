// SPDX-License-Identifier: GPL-3.0-or-later
// Mods phase 0 (notes/re/mods_layout_mount.md, notes/re/mods_layer_prefix.md): the game stacks a Patch layer
// (kind 2, as ReSkate does on PC) over Data when its layout.toc exists. The Patch prefix is moved from the read-only
// /native_data/Patch/ to /mods/patch/, a VFS mount of /data/OrbiSkate/mods made by the plugin (no copy). If that
// mount fails, it goes to /LCU/Patch/ (= /download0/LCU/Patch, the title's download0.dat image) and sync_layer copies
// the layer there. An LCU layer (kind 3, /LCU/layout.toc) is never used: it hides the local skater.
// sync_layer mirrors /data/OrbiSkate/mods/patch/ (subfolders included) into /download0/LCU/Patch/: only files that are
// missing, of another size or older than their source are copied, what the source lost is removed, and nothing else
// stays in /download0/LCU (no folder = no layer). It runs from the prefix hook, on the game thread, right before the
// game tests /LCU/Patch/layout.toc (the game waits for it: CLAUDE.md exception), so a change is read on this boot. If
// /download0 cannot be reached then, a thread retries at +30 s and the next boot reads the layer.

#include "core/common.h"
#include "features/mods/layer.h"

#define LAYER_SRC "/data/OrbiSkate/mods/patch"
#define LCU_ROOT "/download0/LCU"
#define LAYER_DST LCU_ROOT "/Patch"

// Copies through a 1 MiB buffer; a failed copy leaves no file behind, so the next sync copies it again.
static long copy_file(const char *from, const char *to) {
    FILE *in = fopen(from, "rb");
    if (!in)
        return -1;
    FILE *out = fopen(to, "wb");
    char *buf = malloc(1 << 20);
    long total = out && buf ? 0 : -1;
    size_t got;
    while (total >= 0 && (got = fread(buf, 1, 1 << 20, in)) > 0)
        total = fwrite(buf, 1, got, out) == got ? total + (long)got : -1;
    if (total >= 0 && ferror(in))
        total = -1;
    free(buf);
    if (out)
        fclose(out);
    fclose(in);
    if (total < 0)
        sceKernelUnlink(to);
    return total;
}

typedef struct {
    int copied, kept, removed, failed;
    long bytes;
} SyncCount;

// Lists dir; calls fn(dir, name, is_dir, arg) for each entry but "." and "..". Returns 0 if dir cannot be opened.
// FreeBSD dirent: u32 fileno, u16 reclen, u8 type, u8 namlen, name. The buffer is on the heap: the walk recurses on
// the game thread.
static int each_entry(const char *dir, void (*fn)(const char *, const char *, int, void *), void *arg) {
    char *buf = malloc(4096);
    int fd = buf ? sceKernelOpen(dir, 0x20000 /* O_DIRECTORY */, 0) : -1, got;
    if (fd < 0) {
        free(buf);
        return 0;
    }
    while ((got = sceKernelGetdents(fd, buf, 4096)) > 0)
        for (int off = 0; off + 8 <= got;) {
            uint16_t reclen = *(uint16_t *)(void *)(buf + off + 4);
            uint8_t type = (uint8_t)buf[off + 6], namlen = (uint8_t)buf[off + 7];
            if (!reclen)
                break;
            char name[256];
            memcpy(name, buf + off + 8, namlen), name[namlen] = 0;
            off += reclen;
            if (strcmp(name, ".") && strcmp(name, ".."))
                fn(dir, name, type == 4 /* DT_DIR */, arg);
        }
    sceKernelClose(fd);
    free(buf);
    return 1;
}

// Removes dir/name, a folder with all it holds.
static void remove_tree(const char *dir, const char *name, int is_dir, void *arg) {
    SyncCount *n = arg;
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (is_dir) {
        each_entry(path, remove_tree, n);
        sceKernelRmdir(path);
    } else if (sceKernelUnlink(path) == 0) {
        n->removed++;
    }
}

// Paths below are relative to LAYER_SRC and LAYER_DST alike.
static void copy_newer(const char *dir, const char *name, int is_dir, void *arg);
static void sync_tree(const char *rel, SyncCount *n) {
    char src[512], dst[512];
    snprintf(src, sizeof(src), LAYER_SRC "%s", rel);
    snprintf(dst, sizeof(dst), LAYER_DST "%s", rel);
    sceKernelMkdir(dst, 0777);
    each_entry(src, copy_newer, n);
}

// Source side: copies name unless the destination has the same size and is not older.
// ponytail: size + mtime only; a same-size file replaced by an older copy is missed (hash it if that happens).
static void copy_newer(const char *dir, const char *name, int is_dir, void *arg) {
    SyncCount *n = arg;
    char rel[512], from[512], to[512];
    snprintf(rel, sizeof(rel), "%s/%s", dir + strlen(LAYER_SRC), name);
    snprintf(from, sizeof(from), LAYER_SRC "%s", rel);
    snprintf(to, sizeof(to), LAYER_DST "%s", rel);
    if (is_dir) {
        sync_tree(rel, n);
        return;
    }
    OrbisKernelStat a, b;
    if (sceKernelStat(from, &a) != 0)
        return;
    if (sceKernelStat(to, &b) == 0 && b.st_size == a.st_size && b.st_mtim.tv_sec >= a.st_mtim.tv_sec) {
        n->kept++;
        return;
    }
    long size = copy_file(from, to);
    rs_log("OrbiSkate: mods layer: %s -> %s: %ld bytes%s", from, to, size, size < 0 ? " FAILED" : "");
    if (size < 0)
        n->failed++;
    else
        n->copied++, n->bytes += size;
}

// Destination side: removes what the source no longer has.
static void prune_gone(const char *dir, const char *name, int is_dir, void *arg) {
    char rel[512], from[512];
    snprintf(rel, sizeof(rel), "%s/%s", dir + strlen(LAYER_DST), name);
    snprintf(from, sizeof(from), LAYER_SRC "%s", rel);
    OrbisKernelStat st;
    if (sceKernelStat(from, &st) != 0) {
        remove_tree(dir, name, is_dir, arg);
    } else if (is_dir) {
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", dir, name);
        each_entry(path, prune_gone, arg);
    }
}

// /download0/LCU holds the Patch layer only: an LCU layer (/LCU/layout.toc) hides the local skater.
static void keep_patch_only(const char *dir, const char *name, int is_dir, void *arg) {
    if (strcmp(name, "Patch"))
        remove_tree(dir, name, is_dir, arg);
}

static volatile int g_sync; // 0 = not done, 1 = running or done

static void sync_layer(const char *when) {
    if (!__sync_bool_compare_and_swap(&g_sync, 0, 1))
        return;
    OrbisKernelStat root;
    sceKernelMkdir(LCU_ROOT, 0777);
    if (sceKernelStat(LCU_ROOT, &root) != 0) {
        rs_log("OrbiSkate: mods layer: %s: %s unreachable, retried later", when, LCU_ROOT);
        g_sync = 0;
        return;
    }
    uint64_t start = sceKernelGetProcessTime();
    SyncCount n = {0};
    each_entry(LCU_ROOT, keep_patch_only, &n);
    OrbisKernelStat st;
    if (sceKernelStat(LAYER_SRC, &st) != 0) {
        each_entry(LCU_ROOT, remove_tree, &n);
        rs_log("OrbiSkate: mods layer: %s: no %s, no layer (%d file(s) removed)", when, LAYER_SRC, n.removed);
        return;
    }
    sync_tree("", &n);
    each_entry(LAYER_DST, prune_gone, &n);
    rs_log("OrbiSkate: mods layer: %s: %d copied (%ld bytes), %d unchanged, %d removed, %d FAILED, %lu ms", when,
           n.copied, n.bytes, n.kept, n.removed, n.failed,
           (unsigned long)((sceKernelGetProcessTime() - start) / 1000));
}

static void *worker(void *arg) {
    (void)arg;
    sceKernelUsleep(30 * 1000000); // fallback only: the prefix hook syncs at the layout bootstrap
    sync_layer("+30 s, read next boot");
    return NULL;
}

void mods_layer_start(void) {
    if (!cfg_enabled("mods_layer"))
        return;
    if (!rs_thread_start(worker, NULL, 256 * 1024, "mods_layer"))
        rs_log("OrbiSkate: mods layer: scePthreadCreate failed");
}

// Observe-only (notes/re/mods_vfs_exists.md): the game's VFS file-exists test, which the layer code runs on every
// layer's files (sub_7C8A8D0) without opening them, so the open trace never sees what it looks for. Logs the first
// calls (to learn the path form) and every path under an LCU folder, with the answer.
static Detour g_exists_detour;
static volatile int g_exists_installed, g_exists_calls, g_exists_lines;
static uint64_t vfs_exists_logged(uint64_t vfs, const char *path) {
    uint64_t (*original)(uint64_t, const char *) = (uint64_t (*)(uint64_t, const char *))g_exists_detour.StubPtr;
    uint64_t found = original(vfs, path);
    int call = g_exists_calls++;
    if (path && g_exists_lines < 400 && (call < 20 || strstr(path, "LCU") || strstr(path, "lcu"))) {
        g_exists_lines++;
        rs_log("OrbiSkate: mods layer: exists '%.200s' -> %u from 0x%lx", path, (unsigned)(found & 0xff),
               (unsigned long)((uintptr_t)__builtin_return_address(0) - g_base + 0x400000));
    }
    return found;
}

void hook_mods_layer_trace(void) {
    // push rbp / mov rbp,rsp / push r15..r12 / push rbx / sub rsp,0x548: 20 bytes, the next one is RIP-relative.
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x48, 0x05, 0x00, 0x00};
    install_logging_hook("mods_layer", "vfs_file_exists", &g_exists_detour, (void *)vfs_exists_logged, displaced,
                         sizeof(displaced), &g_exists_installed);
}

// Layer prefix by kind (notes/re/mods_layer_prefix.md): sub_7D09180(manager, set, kind, out) appends the prefix of
// `kind` from the path set (Data +16, Patch +40, LCU +64; engine strings: inline when bit 7 of byte 15 is clear, length
// 15 - byte 15, else a heap pointer) and the file name to `out`. Every Patch path (layout_bootstrap's
// Patch/layout.toc test and load, the LCU service's head read) goes through it, so moving the Patch prefix once in
// the set here puts the Patch layer in /mods/patch/ (or the /LCU/Patch/ copy if the mount fails). classify
// (sub_7C89550) still gives it kind 2: the second path element is "patch" (case-insensitive). Only replaces the exact
// stock string; the old heap buffer is leaked (a few bytes, once per set).
#define PATCH_STOCK "/native_data/Patch/"
#define MODS_ROOT "/data/OrbiSkate/mods"
#define PATCH_MOUNTED "/mods/patch/" // VFS /mods = MODS_ROOT: classify sees "patch" as the 2nd element, kind 2
#define PATCH_COPIED "/LCU/Patch/"   // fallback: the copy made by sync_layer

// Mounts MODS_ROOT as the VFS root /mods (notes/re/mods_vfs_mounts.md), as rs_vfs_mount_download0_dir does for
// /LCU: a 120-byte native backend over the real folder, mounted under the fs mutex. Nothing holds that mutex at the
// layout bootstrap; a trylock keeps a wrong guess from hanging the boot. Returns 1 when /mods is mounted.
static int mount_mods(void) {
    typedef uint64_t (*alloc_fn)(uint64_t, uint64_t, uint64_t, uint32_t);
    typedef void (*ctor_fn)(uint64_t, const char *);
    typedef uint8_t (*mount_fn)(uint64_t, uint64_t, const char *);
    alloc_fn alloc = (alloc_fn)checked_function("ui_alloc");
    ctor_fn ctor = (ctor_fn)checked_function("native_fs_ctor");
    mount_fn mount = (mount_fn)checked_function("vfs_mount");
    uint64_t vfs = alloc && ctor && mount ? stall_u64(g_base + ADDR_MEDIA_CATALOG_VFS) : 0;
    uint64_t fs = vfs && readable(vfs + 0x10, 8, NULL, NULL) ? *(uint64_t *)(vfs + 0x10) : 0;
    OrbisKernelStat st;
    if (!fs || sceKernelStat(MODS_ROOT "/patch/layout.toc", &st) != 0) {
        rs_log("OrbiSkate: mods layer: /mods not mounted (functions %d, fs %p, %s/patch/layout.toc %s)",
               alloc && ctor && mount, (void *)fs, MODS_ROOT, fs ? "missing" : "not checked");
        return 0;
    }
    if (scePthreadMutexTrylock((OrbisPthreadMutex *)fs) != 0) {
        rs_log("OrbiSkate: mods layer: VFS mutex busy, /mods not mounted");
        return 0;
    }
    ++*(int *)(fs + 8);
    uint64_t backend = alloc(*(uint64_t *)(g_base + ADDR_VFS_FS_ALLOCATOR), 120, 16,
                             *(uint32_t *)(g_base + ADDR_UI_ALLOC_FLAGS));
    uint8_t ok = 0;
    if (backend) {
        ctor(backend, MODS_ROOT);
        ok = mount(fs, backend, "/mods");
    }
    --*(int *)(fs + 8);
    scePthreadMutexUnlock((OrbisPthreadMutex *)fs);
    rs_log("OrbiSkate: mods layer: VFS /mods -> %s: %s", MODS_ROOT, ok ? "mounted" : "FAILED");
    return ok;
}

static Detour g_prefix_detour;
static volatile int g_prefix_installed, g_prefix_lines, g_prefix_mode; // mode: 0 unset, 1 mounted, 2 copied
static uint64_t layer_prefix_moved(uint64_t manager, uint8_t *set, int kind, uint64_t out) {
    uint64_t (*original)(uint64_t, uint8_t *, int, uint64_t) =
        (uint64_t (*)(uint64_t, uint8_t *, int, uint64_t))g_prefix_detour.StubPtr;
    uint8_t *text = set + 40;
    if (kind == 2 && !g_prefix_mode) {
        if (mount_mods()) {
            g_prefix_mode = 1;
            g_sync = 1; // no copy: the +30 s fallback stands down
            SyncCount n = {0};
            each_entry(LCU_ROOT, remove_tree, &n); // the old copy, and never an LCU layer
        } else {
            g_prefix_mode = 2;
            sync_layer("layout bootstrap");
        }
    }
    const char *moved = g_prefix_mode == 1 ? PATCH_MOUNTED : PATCH_COPIED;
    if (kind == 2 && set && readable((uintptr_t)text, 16, NULL, NULL)) {
        const char *now = (text[15] & 0x80) ? *(const char **)(void *)text : (const char *)text;
        char seen[64] = "";
        if (now && readable((uintptr_t)now, 1, NULL, NULL))
            read_cstr((uintptr_t)now, seen, sizeof(seen));
        if (!strcmp(seen, PATCH_STOCK)) {
            size_t len = strlen(moved); // <= 15: stays inline
            memset(text, 0, 16);
            memcpy(text, moved, len);
            text[15] = (uint8_t)(15 - len);
        }
        if (g_prefix_lines < 8) {
            g_prefix_lines++;
            rs_log("OrbiSkate: mods layer: Patch prefix '%s' -> '%s' (set %p, from 0x%lx)", seen, (const char *)text,
                   (void *)set, (unsigned long)((uintptr_t)__builtin_return_address(0) - g_base + 0x400000));
        }
    }
    return original(manager, set, kind, out);
}

void hook_mods_layer_prefix(void) {
    // push rbp / mov rbp,rsp / push r15..r12 / push rbx / push rax: 14 bytes, no RIP-relative operand.
    static const uint8_t displaced[14] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56,
                                          0x41, 0x55, 0x41, 0x54, 0x53, 0x50};
    install_logging_hook("mods_layer", "layout_layer_prefix", &g_prefix_detour, (void *)layer_prefix_moved, displaced,
                         sizeof(displaced), &g_prefix_installed);
}
