// SPDX-License-Identifier: GPL-3.0-or-later
// Mods (notes/re/mods_layout_mount.md, notes/re/mods_layer_prefix.md, notes/re/mods_vfs_mounts.md): the game stacks a
// Patch layer (kind 2, as ReSkate does on PC) over Data when its layout.toc exists. The Patch prefix is moved from the
// read-only /native_data/Patch/ to /mods/patch/, a VFS mount of /data/OrbiSkate/mods made by the plugin. If the mount
// fails (or there is no /data/OrbiSkate/mods/patch/layout.toc), the prefix stays stock and the game runs without mods.
// An LCU layer (kind 3, /LCU/layout.toc) is never used: it hides the local skater.

#include "core/common.h"
#include "features/mods/layer.h"
#include "modmerge/modmerge.h"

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
// the set here puts the Patch layer in /mods/patch/. classify
// (sub_7C89550) still gives it kind 2: the second path element is "patch" (case-insensitive). Only replaces the exact
// stock string; the old heap buffer is leaked (a few bytes, once per set).
#define PATCH_STOCK "/native_data/Patch/"
#define MODS_ROOT "/data/OrbiSkate/mods"
#define PATCH_MOUNTED "/mods/patch/" // VFS /mods = MODS_ROOT: classify sees "patch" as the 2nd element, kind 2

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
static volatile int g_prefix_installed, g_prefix_lines, g_prefix_mode; // mode: 0 unset, 1 mounted, 2 not mounted
static uint64_t layer_prefix_moved(uint64_t manager, uint8_t *set, int kind, uint64_t out) {
    uint64_t (*original)(uint64_t, uint8_t *, int, uint64_t) =
        (uint64_t (*)(uint64_t, uint8_t *, int, uint64_t))g_prefix_detour.StubPtr;
    uint8_t *text = set + 40;
    if (kind == 2 && !g_prefix_mode) {
        g_prefix_mode = 2; // set first: the merge must not run twice if the game asks again meanwhile
        void *oodle = (void *)checked_function("oodle_lz_decompress");
        if (oodle)
            modmerge_run(oodle); // writes MODS_ROOT/patch/ when the mods changed; the game waits
        else
            rs_log("OrbiSkate: mods layer: no Oodle decoder, mods not merged");
        g_prefix_mode = mount_mods() ? 1 : 2;
    }
    if (kind == 2 && g_prefix_mode == 1 && set && readable((uintptr_t)text, 16, NULL, NULL)) {
        const char *now = (text[15] & 0x80) ? *(const char **)(void *)text : (const char *)text;
        char seen[64] = "";
        if (now && readable((uintptr_t)now, 1, NULL, NULL))
            read_cstr((uintptr_t)now, seen, sizeof(seen));
        if (!strcmp(seen, PATCH_STOCK)) {
            size_t len = strlen(PATCH_MOUNTED); // <= 15: stays inline
            memset(text, 0, 16);
            memcpy(text, PATCH_MOUNTED, len);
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

// features/mods/live.h: a live merge writes into /mods/patch/ only when the game mounted it at boot.
int mods_patch_mounted(void) {
    return g_prefix_mode == 1;
}
