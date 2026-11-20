// SPDX-License-Identifier: GPL-3.0-or-later
// Mods phase 0 (notes/re/mods_layout_mount.md, notes/re/mods_layer_prefix.md): the game stacks a Patch layer
// (kind 2, as ReSkate does on PC) over Data when its layout.toc exists. The Patch prefix is moved from the read-only
// /native_data/Patch/ to /LCU/Patch/ (= /download0/LCU/Patch, the title's download0.dat image, only reachable from
// inside the game process). An LCU layer (kind 3, /LCU/layout.toc) is never used: it hides the local skater.
// This mirrors /data/OrbiSkate/mods/patch/ (subfolders included) into /download0/LCU/Patch/ (all of /download0/LCU
// emptied first; no folder = no layer). The image persists: the next boot reads them.
// File I/O on its own thread after the boot, plus the prefix hook (game thread, data only).

#include "core/common.h"
#include "features/mods/layer.h"

#define LAYER_SRC "/data/OrbiSkate/mods/patch"
#define LCU_ROOT "/download0/LCU"
#define LAYER_DST LCU_ROOT "/Patch"

static int copy_file(const char *from, const char *to) {
    FILE *in = fopen(from, "rb");
    if (!in)
        return -1;
    FILE *out = fopen(to, "wb");
    long total = -1;
    if (out) {
        char buf[16384];
        size_t got;
        total = 0;
        while ((got = fread(buf, 1, sizeof(buf), in)) > 0)
            total = fwrite(buf, 1, got, out) == got && total >= 0 ? total + (long)got : -1;
        fclose(out);
    }
    fclose(in);
    return total < 0 ? -1 : (int)total;
}

// Empties dir (absolute, under LCU_ROOT), subfolders included. Unlink, not truncate: the game may still hold the old files.
static int wipe(const char *dir, int depth) {
    char buf[4096];
    int fd = sceKernelOpen(dir, 0x20000 /* O_DIRECTORY */, 0), got, removed = 0;
    if (fd < 0)
        return 0;
    while ((got = sceKernelGetdents(fd, buf, sizeof(buf))) > 0)
        for (int off = 0; off + 8 <= got;) {
            uint16_t reclen = *(uint16_t *)(void *)(buf + off + 4);
            uint8_t type = (uint8_t)buf[off + 6], namlen = (uint8_t)buf[off + 7];
            if (!reclen)
                break;
            char name[256], path[512];
            memcpy(name, buf + off + 8, namlen), name[namlen] = 0;
            off += reclen;
            if (!strcmp(name, ".") || !strcmp(name, ".."))
                continue;
            snprintf(path, sizeof(path), "%s/%s", dir, name);
            if (type == 4 /* DT_DIR */ && depth > 0) {
                removed += wipe(path, depth - 1);
                sceKernelRmdir(path);
            } else if (type == 8 /* DT_REG */ && sceKernelUnlink(path) == 0) {
                removed++;
            }
        }
    sceKernelClose(fd);
    return removed;
}

// Copies dir (relative to LAYER_SRC, "" = top) into LAYER_DST, subfolders included (the layer mirrors Data: Gen4b/...).
static int stage(const char *rel, int depth) {
    char src[512], buf[4096];
    snprintf(src, sizeof(src), LAYER_SRC "%s", rel);
    int fd = sceKernelOpen(src, 0x20000 /* O_DIRECTORY */, 0);
    if (fd < 0) {
        rs_log("OrbiSkate: mods layer: no %s (0x%08x), nothing to stage", src, fd);
        return 0;
    }
    int got, files = 0;
    // FreeBSD dirent: u32 fileno, u16 reclen, u8 type, u8 namlen, name.
    while ((got = sceKernelGetdents(fd, buf, sizeof(buf))) > 0)
        for (int off = 0; off + 8 <= got;) {
            uint16_t reclen = *(uint16_t *)(void *)(buf + off + 4);
            uint8_t type = (uint8_t)buf[off + 6], namlen = (uint8_t)buf[off + 7];
            if (!reclen)
                break;
            char name[256], sub[512], from[512], to[512];
            memcpy(name, buf + off + 8, namlen), name[namlen] = 0;
            off += reclen;
            if (!strcmp(name, ".") || !strcmp(name, ".."))
                continue;
            snprintf(sub, sizeof(sub), "%s/%s", rel, name);
            snprintf(from, sizeof(from), LAYER_SRC "%s", sub);
            snprintf(to, sizeof(to), LAYER_DST "%s", sub);
            if (type == 4 /* DT_DIR */ && depth > 0) {
                sceKernelMkdir(to, 0777);
                files += stage(sub, depth - 1);
                continue;
            }
            if (type != 8 /* DT_REG */)
                continue;
            int size = copy_file(from, to);
            rs_log("OrbiSkate: mods layer: %s -> %s: %d bytes%s", from, to, size, size < 0 ? " FAILED" : "");
            files++;
        }
    sceKernelClose(fd);
    return files;
}

static void *worker(void *arg) {
    (void)arg;
    sceKernelUsleep(30 * 1000000); // /download0 is mounted by then, and the boot is done
    // /download0/LCU/Patch mirrors the staging folder: removing a file there (or the whole folder) removes it from the
    // layer. The whole of /download0/LCU goes, so no LCU layer (/LCU/layout.toc) from an older build survives.
    rs_log("OrbiSkate: mods layer: %d file(s) of the previous layer removed", wipe(LCU_ROOT, 5));
    sceKernelMkdir(LAYER_DST, 0777);
    rs_log("OrbiSkate: mods layer: %d file(s) staged, the next boot reads them", stage("", 4));
    return NULL;
}

void mods_layer_start(void) {
    if (!cfg_enabled("mods_layer"))
        return;
    if (!rs_thread_start(worker, NULL, 64 * 1024, "mods_layer"))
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
// the set here puts the Patch layer in /LCU/Patch/. classify (sub_7C89550) still gives it kind 2: the second path
// element is "Patch". Only replaces the exact stock string; the old heap buffer is leaked (a few bytes, once per set).
#define PATCH_STOCK "/native_data/Patch/"
#define PATCH_MOVED "/LCU/Patch/"
static Detour g_prefix_detour;
static volatile int g_prefix_installed, g_prefix_lines;
static uint64_t layer_prefix_moved(uint64_t manager, uint8_t *set, int kind, uint64_t out) {
    uint64_t (*original)(uint64_t, uint8_t *, int, uint64_t) =
        (uint64_t (*)(uint64_t, uint8_t *, int, uint64_t))g_prefix_detour.StubPtr;
    uint8_t *text = set + 40;
    if (kind == 2 && set && readable((uintptr_t)text, 16, NULL, NULL)) {
        const char *now = (text[15] & 0x80) ? *(const char **)(void *)text : (const char *)text;
        char seen[64] = "";
        if (now && readable((uintptr_t)now, 1, NULL, NULL))
            read_cstr((uintptr_t)now, seen, sizeof(seen));
        if (!strcmp(seen, PATCH_STOCK)) {
            memset(text, 0, 16);
            memcpy(text, PATCH_MOVED, sizeof(PATCH_MOVED) - 1);
            text[15] = (uint8_t)(15 - (sizeof(PATCH_MOVED) - 1));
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
