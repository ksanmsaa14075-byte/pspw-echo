// SPDX-License-Identifier: GPL-3.0-or-later
// Mods phase 0 (notes/re/mods_layout_mount.md): logs the layout of the game's data and of its download area, and copies
// the top-level TOC files to /data/OrbiSkate/probe/ for the PC. File I/O only, on its own thread: never touches the game.

#include "core/common.h"
#include "features/mods/probe.h"

#define PROBE_DIR "/data/OrbiSkate/probe"
#define PROBE_MAX_LINES 600
#define PROBE_MAX_READS 64 // getdents calls per directory: a PFS directory that never ends cannot hold the thread

static int g_lines;

static int ends_with(const char *s, const char *tail) {
    size_t n = strlen(s), t = strlen(tail);
    return n >= t && !strcmp(s + n - t, tail);
}

static void copy_file(const char *from, const char *name) {
    char to[256];
    snprintf(to, sizeof(to), PROBE_DIR "/%s", name);
    FILE *in = fopen(from, "rb");
    if (!in)
        return;
    FILE *out = fopen(to, "wb");
    if (out) {
        char buf[16384];
        size_t got;
        while ((got = fread(buf, 1, sizeof(buf), in)) > 0)
            fwrite(buf, 1, got, out);
        fclose(out);
        rs_log("OrbiSkate: mods probe: copied %s to %s", from, to);
    }
    fclose(in);
}

// FreeBSD dirent: u32 fileno, u16 reclen, u8 type, u8 namlen, name. CAS archives are counted, not listed.
static void list(const char *dir, int depth, int copy_tocs) {
    int fd = sceKernelOpen(dir, 0x20000 /* O_DIRECTORY */, 0);
    if (fd < 0) {
        rs_log("OrbiSkate: mods probe: %s: open 0x%08x", dir, fd);
        return;
    }
    rs_log("OrbiSkate: mods probe: reading %s", dir); // the last one logged is where a hang is
    char buf[4096];
    int got, cas = 0, reads = 0;
    // Run 1 (44a6755): the boot froze inside Data/Gen4b/configurations. Each read sleeps so this thread never starves the game.
    while (reads++ < PROBE_MAX_READS && (got = sceKernelGetdents(fd, buf, sizeof(buf))) > 0 && !sceKernelUsleep(2000))
        for (int off = 0; off + 8 <= got;) {
            uint16_t reclen = *(uint16_t *)(void *)(buf + off + 4);
            uint8_t type = (uint8_t)buf[off + 6], namlen = (uint8_t)buf[off + 7];
            if (!reclen)
                break;
            char name[256];
            memcpy(name, buf + off + 8, namlen), name[namlen] = 0;
            off += reclen;
            if (!strcmp(name, ".") || !strcmp(name, ".."))
                continue;
            char path[512];
            snprintf(path, sizeof(path), "%s/%s", dir, name);
            if (type == 8 /* DT_REG */ && ends_with(name, ".cas")) {
                cas++;
                continue;
            }
            if (g_lines++ < PROBE_MAX_LINES) {
                OrbisKernelStat st;
                long size = type == 8 && sceKernelStat(path, &st) == 0 ? (long)st.st_size : -1;
                rs_log("OrbiSkate: mods probe: %s %s %ld", type == 4 ? "d" : "f", path, size);
            }
            if (type == 4 /* DT_DIR */ && depth > 0)
                list(path, depth - 1, copy_tocs);
            else if (copy_tocs && type == 8 && depth >= 3 && ends_with(name, ".toc"))
                copy_file(path, name);
        }
    sceKernelClose(fd);
    if (reads > PROBE_MAX_READS || got < 0)
        rs_log("OrbiSkate: mods probe: %s: stopped (reads %d, getdents 0x%08x)", dir, reads, got);
    if (cas)
        rs_log("OrbiSkate: mods probe: %s: %d cas archives", dir, cas);
}

static void *worker(void *arg) {
    (void)arg;
    sceKernelUsleep(30 * 1000000); // after the boot: nothing here may slow it down
    sceKernelMkdir(PROBE_DIR, 0777);
    list("/app0/Data", 4, 1);     // top-level TOCs (depth >= 3: Data/ and Data/<platform>/) are copied for the PC
    list("/download0", 3, 0);     // the game's own LCU/ and content_packs/ (rs_vfs_mount_download0_dir)
    list("/app0", 0, 0);
    rs_log("OrbiSkate: mods probe: done (%d entries)", g_lines);
    return NULL;
}

void mods_probe_start(void) {
    if (!cfg_enabled("mods_probe"))
        return;
    if (!rs_thread_start(worker, NULL, 256 * 1024, "mods_probe"))
        rs_log("OrbiSkate: mods probe: scePthreadCreate failed");
}
