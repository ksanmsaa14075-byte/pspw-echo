// SPDX-License-Identifier: GPL-3.0-or-later
// Mods phase 0 (notes/re/mods_layout_mount.md): the game stacks /download0/LCU/layout.toc over Data natively, but
// /download0 is the title's download0.dat image, only reachable from inside the game process. This copies the files
// of /data/OrbiSkate/mods/lcu/ (subfolders included) into /download0/LCU/. The image persists: the next boot reads them.
// File I/O only, own thread, after the boot.

#include "core/common.h"
#include "features/mods/layer.h"

#define LAYER_SRC "/data/OrbiSkate/mods/lcu"
#define LAYER_DST "/download0/LCU"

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
            FILE *prev = fopen(to, "rb"); // left by the previous boot? (does the game keep it)
            long kept = -1;
            if (prev) {
                fseek(prev, 0, SEEK_END), kept = ftell(prev);
                fclose(prev);
            }
            rs_log("OrbiSkate: mods layer: %s before copy: %ld bytes%s", to, kept, kept < 0 ? " (absent)" : "");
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
    rs_log("OrbiSkate: mods layer: %d file(s) staged, the next boot reads them", stage("", 4));
    return NULL;
}

void mods_layer_start(void) {
    if (!cfg_enabled("mods_layer"))
        return;
    if (!rs_thread_start(worker, NULL, 64 * 1024, "mods_layer"))
        rs_log("OrbiSkate: mods layer: scePthreadCreate failed");
}
