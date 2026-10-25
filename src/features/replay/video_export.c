// SPDX-License-Identifier: GPL-3.0-or-later
//
// Replay video export, see features/replay/video_export.h. The grab runs on the overlay's flip thread, right after the
// game's flip (the buffer is on screen, no longer written), into one of two frame slots; the encoder thread turns the slot
// into a JPEG and appends it to the AVI. Two slots and a drop-when-busy rule keep the game's frame rate untouched: a
// capture is best effort, never back pressure on the flip thread.
//
// The frame slots, the JPEG output and the AVI frame-size array live in BSS (the plugin's own memory), never in the game's
// heap: 4.15 MB for the two BGRA slots, 1.6 MB for the JPEG buffer, 64 KB for the sizes.

#include "core/common.h"

#include "features/overlay/overlay.h"
#include "features/replay/avi_writer.h"
#include "features/replay/jpeg_encoder.h"
#include "features/replay/video_export.h"

#define VE_W 960
#define VE_H 540
#define VE_FPS 30
#define VE_QUALITY 75
#define VE_SLOTS 2
#define VE_MAX_FRAMES 16384 // 9 minutes at 30 fps: beyond that the AVI is written without its index
#define VE_JPEG_CAP ((size_t)VE_W * VE_H * 3 + 65536)
#define VE_DIR RS_LOG_DIR "/replays"

#define RS_SEEK_SET 0
#define RS_SEEK_END 2

static uint8_t g_frame[VE_SLOTS][VE_W * VE_H * 4];
static uint8_t g_jpeg[VE_JPEG_CAP];
static uint32_t g_sizes[VE_MAX_FRAMES];

enum { SLOT_IDLE = 0, SLOT_FILLING, SLOT_READY, SLOT_BUSY };
static int g_slot_state[VE_SLOTS];
static uint32_t g_slot_session[VE_SLOTS];

static volatile int g_active, g_stop, g_done;
static volatile uint32_t g_session;
static volatile uint32_t g_frames, g_dropped, g_errors, g_grab_failed;
static volatile uint64_t g_bytes;
static volatile uint64_t g_grab_us, g_encode_us;
static volatile uint32_t g_grab_n, g_encode_n;
static uint64_t g_start_us;

static avi_writer g_avi;
static int32_t g_fd = -1;
static char g_path[sizeof(((RsVideoExportStatus *)0)->path)];

// ---- AVI I/O over libkernel files ----

static int ve_write(void *ctx, const void *buf, size_t len) {
    int32_t fd = *(const int32_t *)ctx;
    size_t done = 0;
    while (done < len) {
        int64_t n = (int64_t)sceKernelWrite(fd, (const char *)buf + done, len - done);
        if (n <= 0)
            return -1;
        done += (size_t)n;
    }
    return (int)len;
}

static int ve_seek(void *ctx, int64_t off) {
    int32_t fd = *(const int32_t *)ctx;
    return (int64_t)sceKernelLseek(fd, (off_t)off, RS_SEEK_SET) == off ? 0 : -1;
}

// ---- encoder thread ----

static void *ve_thread(void *arg) {
    (void)arg;
    uint32_t session = __atomic_load_n(&g_session, __ATOMIC_ACQUIRE);
    for (;;) {
        int stop = __atomic_load_n(&g_stop, __ATOMIC_ACQUIRE);
        int slot = -1;
        for (int i = 0; i < VE_SLOTS; i++)
            if (__atomic_load_n(&g_slot_state[i], __ATOMIC_ACQUIRE) == SLOT_READY &&
                __atomic_load_n(&g_slot_session[i], __ATOMIC_ACQUIRE) == session) {
                slot = i;
                break;
            }
        if (slot < 0) {
            if (stop)
                break;
            sceKernelUsleep(1000); // a flip arrives every 33 ms; 1 ms only costs latency when it waits
            continue;
        }
        __atomic_store_n(&g_slot_state[slot], SLOT_BUSY, __ATOMIC_RELEASE);
        uint64_t t0 = sceKernelGetProcessTime();
        size_t n = jpeg_encode_bgra(g_jpeg, sizeof(g_jpeg), g_frame[slot], VE_W, VE_H, VE_W * 4, VE_QUALITY);
        int ok = n > 0 && avi_add_frame(&g_avi, g_jpeg, (uint32_t)n);
        uint64_t dt = sceKernelGetProcessTime() - t0;
        g_encode_us += dt, g_encode_n++;
        if (ok) {
            g_frames++;
            g_bytes = (uint64_t)g_avi.pos;
        } else {
            g_errors++;
            rs_log("OrbiSkate: video export: frame %u failed (jpeg %lu bytes, avi ok %d)", (unsigned)g_frames, (unsigned long)n,
                   g_avi.ok);
        }
        __atomic_store_n(&g_slot_state[slot], SLOT_IDLE, __ATOMIC_RELEASE);
        if (stop)
            break;
    }
    rs_log("OrbiSkate: video export: encoder done, %u frames, %u dropped, %u errors, encode avg %.2f ms",
           (unsigned)g_frames, (unsigned)g_dropped, (unsigned)g_errors,
           g_encode_n ? (double)g_encode_us / (double)g_encode_n / 1000.0 : 0.0);
    __atomic_store_n(&g_done, 1, __ATOMIC_RELEASE);
    return NULL;
}

// ---- start / stop ----

static void ve_stop(void);

int video_export_toggle(void) {
    if (__atomic_load_n(&g_active, __ATOMIC_ACQUIRE)) {
        ve_stop();
        return 0;
    }

    sceKernelMkdir(VE_DIR, 0777);
    snprintf(g_path, sizeof(g_path), VE_DIR "/replay-%llu.avi", (unsigned long long)(sceKernelGetProcessTime() / 1000));
    int32_t fd = sceKernelOpen(g_path, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0666);
    if (fd < 0) {
        rs_log("OrbiSkate: video export: cannot create %s (0x%x)", g_path, (unsigned)fd);
        g_path[0] = 0;
        return 0;
    }
    g_fd = fd;
    avi_io io = {ve_write, ve_seek, &g_fd};
    __atomic_add_fetch(&g_session, 1, __ATOMIC_ACQ_REL);
    for (int i = 0; i < VE_SLOTS; i++)
        __atomic_store_n(&g_slot_state[i], SLOT_IDLE, __ATOMIC_RELEASE);
    g_frames = g_dropped = g_errors = g_grab_failed = 0, g_bytes = 0;
    g_grab_us = g_encode_us = 0, g_grab_n = g_encode_n = 0;
    if (!avi_open(&g_avi, io, VE_W, VE_H, VE_FPS, g_sizes, VE_MAX_FRAMES)) {
        rs_log("OrbiSkate: video export: AVI header failed (0x%x)", (unsigned)fd);
        sceKernelClose(fd), g_fd = -1, g_path[0] = 0;
        return 0;
    }
    g_start_us = sceKernelGetProcessTime();
    g_stop = 0, g_done = 0;
    if (!rs_thread_start(ve_thread, NULL, 256 * 1024, "orbiskate_video")) {
        rs_log("OrbiSkate: video export: cannot start the encoder thread");
        avi_close(&g_avi, 0);
        sceKernelClose(g_fd), g_fd = -1, g_path[0] = 0;
        return 0;
    }
    __atomic_store_n(&g_active, 1, __ATOMIC_RELEASE);
    rs_log("OrbiSkate: video export: recording to %s (%dx%d, q%d, %u slots)", g_path, VE_W, VE_H, VE_QUALITY, VE_SLOTS);
    return 1;
}

static void ve_stop(void) {
    if (!__atomic_load_n(&g_active, __ATOMIC_ACQUIRE))
        return;
    __atomic_store_n(&g_active, 0, __ATOMIC_RELEASE);
    __atomic_add_fetch(&g_session, 1, __ATOMIC_ACQ_REL); // frames still in a slot belong to the old session
    __atomic_store_n(&g_stop, 1, __ATOMIC_RELEASE);
    int done = 0;
    for (int i = 0; i < 3000 && !(done = __atomic_load_n(&g_done, __ATOMIC_ACQUIRE)); i++)
        sceKernelUsleep(1000);
    int64_t duration_ms = (int64_t)((sceKernelGetProcessTime() - g_start_us) / 1000);
    if (!done) { // a stuck encoder: leave the writer and the file alone rather than close them under it
        rs_log("OrbiSkate: video export: encoder still busy after 3 s, leaving %s as it is", g_path);
        return;
    }
    int ok = avi_close(&g_avi, duration_ms);
    off_t size = sceKernelLseek(g_fd, 0, RS_SEEK_END);
    if (size > 0)
        g_bytes = (uint64_t)size;
    sceKernelClose(g_fd), g_fd = -1;
    if (!ok)
        rs_log("OrbiSkate: video export: AVI close failed");
    rs_log("OrbiSkate: video export: %s stopped after %lld ms: %u frames (%.1f fps), %u dropped, %u errors, grab avg %.2f ms, "
           "encode avg %.2f ms",
           g_path, (long long)duration_ms, (unsigned)g_frames,
           duration_ms > 0 ? (double)g_frames * 1000.0 / (double)duration_ms : 0.0, (unsigned)g_dropped, (unsigned)g_errors,
           g_grab_n ? (double)g_grab_us / (double)g_grab_n / 1000.0 : 0.0,
           g_encode_n ? (double)g_encode_us / (double)g_encode_n / 1000.0 : 0.0);
}

int video_export_active(void) { return __atomic_load_n(&g_active, __ATOMIC_ACQUIRE); }

// ---- the flip thread's side ----

void video_export_on_flip(const void *buf) {
    if (!__atomic_load_n(&g_active, __ATOMIC_ACQUIRE))
        return;
    // 30 fps ceiling: with fps60 on, the game flips twice as often; grabbing one flip in two keeps the file at ~30 fps
    // rather than doubling its size for no visible gain.
    static uint64_t last_us;
    uint64_t now = sceKernelGetProcessTime();
    if (last_us && now - last_us < 25000)
        return;
    last_us = now;
    uint32_t session = __atomic_load_n(&g_session, __ATOMIC_ACQUIRE);
    int slot = -1;
    for (int i = 0; i < VE_SLOTS; i++)
        if (__atomic_load_n(&g_slot_state[i], __ATOMIC_RELAXED) == SLOT_IDLE) {
            slot = i;
            break;
        }
    if (slot < 0) {
        g_dropped++;
        return;
    }
    __atomic_store_n(&g_slot_state[slot], SLOT_FILLING, __ATOMIC_RELAXED);
    uint64_t t0 = sceKernelGetProcessTime();
    int ok = overlay_grab_frame(buf, g_frame[slot], VE_W, VE_H);
    g_grab_us += sceKernelGetProcessTime() - t0, g_grab_n++;
    if (!ok) {
        g_grab_failed++;
        if (g_grab_failed == 1)
            rs_log("OrbiSkate: video export: the overlay cannot grab the screen (layout or pixel format), frames will be dropped");
    }
    if (ok && __atomic_load_n(&g_active, __ATOMIC_ACQUIRE) && session == __atomic_load_n(&g_session, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&g_slot_session[slot], session, __ATOMIC_RELAXED);
        __atomic_store_n(&g_slot_state[slot], SLOT_READY, __ATOMIC_RELEASE);
    } else
        __atomic_store_n(&g_slot_state[slot], SLOT_IDLE, __ATOMIC_RELEASE);
}

void video_export_status(RsVideoExportStatus *out) {
    memset(out, 0, sizeof(*out));
    out->active = __atomic_load_n(&g_active, __ATOMIC_ACQUIRE);
    out->frames = g_frames, out->dropped = g_dropped, out->errors = g_errors, out->grab_failed = g_grab_failed;
    out->grab_ms = g_grab_n ? (double)g_grab_us / (double)g_grab_n / 1000.0 : 0.0;
    out->encode_ms = g_encode_n ? (double)g_encode_us / (double)g_encode_n / 1000.0 : 0.0;
    out->mb = (double)g_bytes / (1024.0 * 1024.0);
    snprintf(out->path, sizeof(out->path), "%s", g_path);
    if (out->active) {
        uint64_t elapsed = sceKernelGetProcessTime() - g_start_us;
        out->fps = elapsed ? (double)g_frames * 1e6 / (double)elapsed : 0.0;
    }
}
