// SPDX-License-Identifier: GPL-3.0-or-later

#include "features/replay/avi_writer.h"

#include <string.h>

#define AVI_RIFF_HDR 12
#define AVI_AVIH_LEN 56
#define AVI_STRH_LEN 56
#define AVI_STRF_LEN 40
#define AVI_STRH_CHUNK (8 + AVI_STRH_LEN)
#define AVI_STRF_CHUNK (8 + AVI_STRF_LEN)
#define AVI_STRL_SIZE (4 + AVI_STRH_CHUNK + AVI_STRF_CHUNK) // LIST 'strl' size field
#define AVI_HDRL_BODY (8 + AVI_AVIH_LEN + 8 + AVI_STRL_SIZE)
#define AVI_HDRL_SIZE (4 + AVI_HDRL_BODY)

static void put16(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static int wr(avi_writer *w, const void *buf, size_t len) {
    if (!w->ok)
        return 0;
    if (len && w->io.write(w->io.ctx, buf, len) != (int)len) {
        w->ok = 0;
        return 0;
    }
    w->pos += (int64_t)len;
    return 1;
}

// Writes a chunk header, then the caller's payload. `size` is written now (the chunks here are all fixed size).
static int wr_chunk(avi_writer *w, const char *tag, const void *buf, size_t len) {
    uint8_t h[8];
    memcpy(h, tag, 4);
    put32(h + 4, (uint32_t)len);
    return wr(w, h, 8) && wr(w, buf, len);
}

static int patch32(avi_writer *w, int64_t off, uint32_t v) {
    uint8_t b[4];
    put32(b, v);
    if (!w->ok)
        return 0;
    if (w->io.seek(w->io.ctx, off) != 0 || w->io.write(w->io.ctx, b, 4) != 4) {
        w->ok = 0;
        return 0;
    }
    return 1;
}

int avi_open(avi_writer *w, avi_io io, int width, int height, int fps, uint32_t *sizes, uint32_t max_frames) {
    uint8_t b[AVI_AVIH_LEN];
    static const uint8_t zero4[4] = {0, 0, 0, 0};

    memset(w, 0, sizeof(*w));
    w->io = io, w->width = (uint32_t)width, w->height = (uint32_t)height, w->fps = fps > 0 ? (uint32_t)fps : 30;
    w->sizes = sizes, w->max_frames = sizes ? max_frames : 0;
    w->ok = 1;
    if (width <= 0 || height <= 0 || width > 65535 || height > 65535)
        return 0;

    // RIFF 'AVI ' (size patched at close)
    w->riff_size_pos = 4;
    wr(w, "RIFF", 4);
    wr(w, zero4, 4);
    wr(w, "AVI ", 4);

    // LIST 'hdrl'
    w->movi_size_pos = -1;
    put32(b, AVI_HDRL_SIZE), wr(w, "LIST", 4), wr(w, b, 4), wr(w, "hdrl", 4);

    // 'avih'
    memset(b, 0, sizeof(b));
    put32(b + 0, 1000000u / (uint32_t)fps); // dwMicroSecPerFrame
    put32(b + 12, 0x10);                    // dwFlags: AVIF_HASINDEX
    put32(b + 24, 1);                       // dwStreams
    put32(b + 32, (uint32_t)width);
    put32(b + 36, (uint32_t)height);
    w->avih_pos = w->pos + 8;
    if (!wr_chunk(w, "avih", b, sizeof(b)))
        return 0;

    // LIST 'strl' with 'strh' and 'strf'
    put32(b, AVI_STRL_SIZE), wr(w, "LIST", 4), wr(w, b, 4), wr(w, "strl", 4);

    memset(b, 0, sizeof(b));
    memcpy(b, "vids", 4);
    memcpy(b + 4, "MJPG", 4);
    put32(b + 20, 1);            // dwScale
    put32(b + 24, (uint32_t)fps); // dwRate
    put32(b + 40, 0xffffffffu);  // dwQuality: default
    put16(b + 48 + 4, (uint32_t)width);
    put16(b + 48 + 6, (uint32_t)height);
    w->strh_pos = w->pos + 8;
    if (!wr_chunk(w, "strh", b, sizeof(b)))
        return 0;

    memset(b, 0, sizeof(b));
    put32(b + 0, AVI_STRF_LEN); // biSize
    put32(b + 4, (uint32_t)width);
    put32(b + 8, (uint32_t)height);
    put16(b + 12, 1);  // biPlanes
    put16(b + 14, 24); // biBitCount
    memcpy(b + 16, "MJPG", 4);
    put32(b + 20, (uint32_t)width * (uint32_t)height * 3); // biSizeImage
    if (!wr_chunk(w, "strf", b, AVI_STRF_LEN))
        return 0;

    // LIST 'movi'
    w->movi_size_pos = w->pos + 4;
    wr(w, "LIST", 4);
    wr(w, zero4, 4); // placeholder, patched at close
    w->movi_tag_pos = w->pos;
    wr(w, "movi", 4);
    return 1;
}

int avi_add_frame(avi_writer *w, const void *jpeg, uint32_t len) {
    uint8_t h[8];
    if (!w->ok || !jpeg || len == 0)
        return 0;
    if (w->frames < w->max_frames)
        w->sizes[w->frames] = len;
    memcpy(h, "00dc", 4);
    put32(h + 4, len);
    if (!wr(w, h, 8) || !wr(w, jpeg, len))
        return 0;
    if (len & 1) {
        uint8_t pad = 0;
        if (!wr(w, &pad, 1))
            return 0;
    }
    if (len > w->max_frame_bytes)
        w->max_frame_bytes = len;
    w->frames++;
    return 1;
}

// Greatest common divisor, to keep dwRate/dwScale small.
static uint32_t gcd32(uint32_t a, uint32_t b) {
    while (b) {
        uint32_t t = a % b;
        a = b, b = t;
    }
    return a ? a : 1;
}

int avi_close(avi_writer *w, int64_t duration_ms) {
    int64_t movi_end, file_end;
    uint32_t count = w->frames, scale = w->fps, rate = 1000000 / (w->fps ? w->fps : 30), usec;

    if (!w->ok)
        return 0;

    if (count > w->max_frames)
        count = 0; // too many frames for the caller's array: no index (the file still plays)

    movi_end = w->pos; // end of the last frame chunk, before the index

    // 'idx1': one entry per frame, offsets relative to the 'movi' fourcc.
    if (count) {
        uint8_t h[8];
        memcpy(h, "idx1", 4);
        put32(h + 4, count * 16);
        if (!wr(w, h, 8))
            return 0;
        int64_t off = 4;
        for (uint32_t i = 0; i < count; i++) {
            uint8_t e[16];
            uint32_t len = w->sizes[i];
            memcpy(e, "00dc", 4);
            put32(e + 4, 0x10); // AVIIF_KEYFRAME
            put32(e + 8, (uint32_t)off);
            put32(e + 12, len);
            if (!wr(w, e, sizeof(e)))
                return 0;
            off += 8 + len + (len & 1);
        }
    }

    file_end = w->pos;

    // Rate: when the wall time is known, play the frames back at the speed they were taken (dwRate/dwScale, and
    // dwMicroSecPerFrame for the players that only look at that one).
    if (duration_ms > 0 && w->frames) {
        uint32_t d = (uint32_t)(duration_ms > 0xffffffffll ? 0xffffffffll : duration_ms), g;
        usec = (uint32_t)((duration_ms * 1000) / (int64_t)w->frames);
        rate = w->frames * 1000u, scale = d;
        g = gcd32(rate, scale), rate /= g, scale /= g;
    } else {
        usec = 1000000u / (w->fps ? w->fps : 30);
    }

    // Patch the sizes and the counts (the seek leaves the position wherever the last patch ended: the file size is
    // set by the last write, and every patch is inside the file already written).
    if (!patch32(w, w->riff_size_pos, (uint32_t)(file_end - 8)) ||
        !patch32(w, w->movi_size_pos, (uint32_t)(movi_end - w->movi_size_pos - 4)))
        return 0;
    if (!w->frames)
        return w->ok;

    if (!patch32(w, w->avih_pos + 0, usec) || !patch32(w, w->avih_pos + 16, w->frames) ||
        !patch32(w, w->avih_pos + 12, count ? 0x10 : 0) || !patch32(w, w->avih_pos + 28, w->max_frame_bytes) ||
        !patch32(w, w->avih_pos + 4, duration_ms > 0 ? (uint32_t)((file_end * 1000) / duration_ms) : 0))
        return 0;
    if (!patch32(w, w->strh_pos + 20, scale) || !patch32(w, w->strh_pos + 24, rate) ||
        !patch32(w, w->strh_pos + 32, w->frames) || !patch32(w, w->strh_pos + 36, w->max_frame_bytes))
        return 0;
    return w->ok;
}
