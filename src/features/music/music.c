// SPDX-License-Identifier: GPL-3.0-or-later

// Local music player. ReSkate (Extension/Music/music_inject.cpp, local_music_playback.cpp) puts its songs into the game's own
// music player; on PS4 that player's audio path is not reversed yet, so the songs play on a system audio port of their own
// (as the voice chat does, features/multiplayer/voice.c) and the game's music is turned down in its own audio options.
// Untested on console.
//
// Files: RS_MUSIC_DIR/*.ogg (stb_vorbis, from the OpenOrbis toolchain, public domain / MIT) and *.wav (16-bit PCM, mono or
// stereo, any rate), in name order. Output: 48 kHz stereo s16, resampled linearly.

#define NDEBUG // stb_vorbis asserts: the plugin links no __assert_fail
#include "core/common.h"
#include "core/config.h"
#include "features/music/music.h"

#include <orbis/AudioOut.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#include <stb/stb_vorbis.c>
#pragma clang diagnostic pop

#define RS_MUSIC_MAX 256
#define RS_MUSIC_GRAIN 1024 // 48 kHz frames per sceAudioOutOutput (21 ms)

static char g_name[RS_MUSIC_MAX][96]; // written by the music thread on a scan
static char g_ext[RS_MUSIC_MAX];      // 'o' ogg, 'w' wav
static volatile int g_count, g_current = -1, g_paused, g_shuffle, g_volume = -1, g_on = -1, g_started, g_scanned;
static volatile int g_cmd, g_cmd_arg; // a request from the menu, taken by the music thread
static volatile int g_pos, g_len, g_error;
enum { CMD_NONE, CMD_PLAY, CMD_NEXT, CMD_PREVIOUS, CMD_STOP, CMD_RESCAN };

typedef struct {
    stb_vorbis *ogg;
    FILE *wav;
    int channels, rate;
    uint32_t wav_left; // bytes of samples left in the data chunk
    uint64_t done, total;
    int16_t buf[2048 * 2];
    int have, at; // frames in buf, next frame
} track;

static int ends_with(const char *s, const char *ext) {
    size_t n = strlen(s), e = strlen(ext);
    return n > e && strcasecmp(s + n - e, ext) == 0;
}

static int by_name(const void *a, const void *b) { return strcasecmp((const char *)a, (const char *)b); }

// The folder, read with sceKernelGetdents (FreeBSD dirent: u32 fileno, u16 reclen, u8 type, u8 namlen, name).
static void scan(void) {
    static char names[RS_MUSIC_MAX][100];
    int n = 0, fd = sceKernelOpen(RS_MUSIC_DIR, 0x20000 /* O_DIRECTORY */, 0);
    if (fd < 0) {
        sceKernelMkdir(RS_MUSIC_DIR, 0777);
    } else {
        char buf[4096];
        int got;
        while (n < RS_MUSIC_MAX && (got = sceKernelGetdents(fd, buf, sizeof(buf))) > 0)
            for (int off = 0; off + 8 <= got && n < RS_MUSIC_MAX;) {
                uint16_t reclen = *(uint16_t *)(void *)(buf + off + 4);
                uint8_t namlen = (uint8_t)buf[off + 7];
                if (!reclen)
                    break;
                const char *name = buf + off + 8;
                if (buf[off + 6] == 8 /* DT_REG */ && namlen < sizeof(names[0]) &&
                    (ends_with(name, ".ogg") || ends_with(name, ".wav")))
                    memcpy(names[n], name, namlen), names[n][namlen] = 0, n++;
                off += reclen;
            }
        sceKernelClose(fd);
    }
    qsort(names, (size_t)n, sizeof(names[0]), by_name);
    for (int i = 0; i < n; i++) { // ponytail: the menu may read a name being rewritten here, a muddle for one frame
        size_t len = strlen(names[i]);
        g_ext[i] = names[i][len - 3] | 0x20;
        snprintf(g_name[i], sizeof(g_name[i]), "%.*s", (int)(len - 4), names[i]);
    }
    g_count = n;
    __atomic_store_n(&g_scanned, 1, __ATOMIC_RELEASE);
    rs_log("OrbiSkate: music: %d track(s) in %s", n, RS_MUSIC_DIR);
}

static void track_close(track *t) {
    if (t->ogg)
        stb_vorbis_close(t->ogg);
    if (t->wav)
        fclose(t->wav);
    memset(t, 0, sizeof(*t));
}

static int wav_open(track *t, const char *path) {
    FILE *f = fopen(path, "rb");
    uint8_t h[12], c[8], fmt[16];
    if (!f)
        return 0;
    int fmt_ok = 0;
    if (fread(h, 1, 12, f) == 12 && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4))
        while (fread(c, 1, 8, f) == 8) {
            uint32_t size = (uint32_t)c[4] | (uint32_t)c[5] << 8 | (uint32_t)c[6] << 16 | (uint32_t)c[7] << 24;
            if (!memcmp(c, "fmt ", 4) && size >= 16 && fread(fmt, 1, 16, f) == 16) {
                int format = fmt[0] | fmt[1] << 8, bits = fmt[14] | fmt[15] << 8;
                t->channels = fmt[2] | fmt[3] << 8;
                t->rate = (int)((uint32_t)fmt[4] | (uint32_t)fmt[5] << 8 | (uint32_t)fmt[6] << 16 | (uint32_t)fmt[7] << 24);
                fmt_ok = (format == 1 || format == 0xfffe) && bits == 16 && (t->channels == 1 || t->channels == 2) &&
                         t->rate >= 8000 && t->rate <= 192000;
                size -= 16;
            } else if (!memcmp(c, "data", 4) && fmt_ok) {
                t->wav = f, t->wav_left = size, t->total = size / (uint32_t)(2 * t->channels);
                return 1;
            }
            if (fseek(f, (long)(size + (size & 1)), SEEK_CUR))
                break;
        }
    fclose(f);
    return 0;
}

static int track_open(track *t, int index) {
    char path[160];
    track_close(t);
    snprintf(path, sizeof(path), "%s/%s.%s", RS_MUSIC_DIR, g_name[index], g_ext[index] == 'o' ? "ogg" : "wav");
    int ok;
    if (g_ext[index] == 'o') {
        int err = 0;
        t->ogg = stb_vorbis_open_filename(path, &err, NULL);
        ok = t->ogg != NULL;
        if (ok) {
            stb_vorbis_info info = stb_vorbis_get_info(t->ogg);
            t->rate = (int)info.sample_rate, t->channels = 2;
            t->total = stb_vorbis_stream_length_in_samples(t->ogg);
        }
    } else {
        ok = wav_open(t, path);
    }
    rs_log("OrbiSkate: music: %s %s (%d Hz)", ok ? "playing" : "cannot read", path, t->rate);
    return ok && t->rate > 0;
}

// One stereo frame of the track, 0 at its end.
static int track_frame(track *t, int16_t lr[2]) {
    if (t->at >= t->have) {
        t->at = t->have = 0;
        if (t->ogg) {
            t->have = stb_vorbis_get_samples_short_interleaved(t->ogg, 2, t->buf, 2048 * 2);
        } else if (t->wav) {
            size_t want = 2048u * (size_t)t->channels * 2;
            if (want > t->wav_left)
                want = t->wav_left;
            size_t got = fread(t->buf, 1, want, t->wav) / (size_t)(2 * t->channels);
            t->wav_left -= (uint32_t)(got * (size_t)(2 * t->channels));
            if (t->channels == 1)
                for (int i = (int)got - 1; i >= 0; i--)
                    t->buf[2 * i + 1] = t->buf[2 * i] = t->buf[i];
            t->have = (int)got;
        }
        if (t->have <= 0)
            return 0;
    }
    lr[0] = t->buf[2 * t->at], lr[1] = t->buf[2 * t->at + 1];
    t->at++, t->done++;
    return 1;
}

static int pick_next(int from, int step) {
    const int n = g_count;
    if (n <= 0)
        return -1;
    if (g_shuffle && n > 1 && step > 0) {
        int r = (int)(sceKernelGetProcessTime() % (uint64_t)(n - 1));
        return (from + 1 + r) % n;
    }
    return ((from < 0 ? 0 : from + step) % n + n) % n;
}

static void *music_thread(void *arg) {
    (void)arg;
    static track t; // 8 KB of samples: off the stack, which stb_vorbis uses (alloca)
    int32_t port = -1;
    int16_t out[RS_MUSIC_GRAIN * 2], cur[2] = {0, 0}, nxt[2] = {0, 0};
    float frac = 0, step = 1;
    int failed = 0;
    scan();
    for (;;) {
        int cmd = __atomic_exchange_n(&g_cmd, CMD_NONE, __ATOMIC_ACQ_REL), want = -1;
        if (!g_on)
            cmd = CMD_STOP;
        if (cmd == CMD_RESCAN)
            track_close(&t), g_current = -1, scan();
        else if (cmd == CMD_PLAY)
            want = g_cmd_arg;
        else if (cmd == CMD_NEXT)
            want = pick_next(g_current, 1);
        else if (cmd == CMD_PREVIOUS)
            want = t.rate && t.done > (uint64_t)t.rate * 3 ? g_current : pick_next(g_current, -1);
        else if (cmd == CMD_STOP && g_current >= 0)
            track_close(&t), g_current = -1, g_pos = g_len = 0;
        if (want >= 0 && want < g_count) {
            g_paused = 0;
            if (track_open(&t, want)) {
                g_current = want, failed = 0, g_error = 0;
                step = (float)t.rate / 48000.0f, frac = 0;
                track_frame(&t, cur), track_frame(&t, nxt);
            } else {
                g_error = 1, g_current = want;
                if (++failed < g_count) // the next one, until each was tried once
                    g_cmd = CMD_NEXT;
                else
                    track_close(&t), g_current = -1, failed = 0;
            }
        }
        if (g_current < 0 || !t.rate) {
            if (port >= 0)
                sceAudioOutClose(port), port = -1;
            sceKernelUsleep(100000);
            continue;
        }
        if (port < 0) {
            port = sceAudioOutOpen(255 /* system user */, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0, RS_MUSIC_GRAIN, 48000,
                                   ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
            if (port < 0) {
                rs_log("OrbiSkate: music: no audio port (sceAudioOutOpen 0x%08x)", (unsigned)port);
                g_error = port;
                track_close(&t), g_current = -1;
                continue;
            }
        }
        const float gain = (float)g_volume / 100.0f;
        int ended = 0;
        for (int i = 0; i < RS_MUSIC_GRAIN; i++) {
            if (g_paused || ended) {
                out[2 * i] = out[2 * i + 1] = 0;
                continue;
            }
            for (int c = 0; c < 2; c++)
                out[2 * i + c] = (int16_t)(((float)cur[c] + (float)(nxt[c] - cur[c]) * frac) * gain);
            for (frac += step; frac >= 1.0f; frac -= 1.0f) {
                cur[0] = nxt[0], cur[1] = nxt[1];
                if (!track_frame(&t, nxt))
                    ended = 1, nxt[0] = nxt[1] = 0;
            }
        }
        g_pos = (int)(t.done / (uint64_t)t.rate), g_len = (int)(t.total / (uint64_t)t.rate);
        if (ended && g_cmd == CMD_NONE)
            g_cmd = CMD_NEXT;
        if (sceAudioOutOutput(port, out) < 0) // blocks until the previous grain played: paces the thread
            sceAudioOutClose(port), port = -1;
    }
    return NULL;
}

static void post(int cmd, int arg) {
    if (!music_enabled())
        return;
    music_volume(); // read from the config here: the music thread only reads g_volume
    if (!g_started) {
        g_started = 1;
        if (!rs_thread_start(music_thread, NULL, 256 * 1024, "OrbiSkateMusic")) {
            rs_log("OrbiSkate: music: thread start failed");
            return;
        }
    }
    g_cmd_arg = arg;
    __atomic_store_n(&g_cmd, cmd, __ATOMIC_RELEASE);
}

int music_enabled(void) {
    if (g_on < 0)
        g_on = cfg_enabled("music");
    return g_on;
}
void music_set_enabled(int on) {
    g_on = on ? 1 : 0;
    cfg_set("music", g_on);
    if (g_on && !g_started)
        post(CMD_RESCAN, 0);
}
int music_track_count(void) {
    if (!g_started)
        post(CMD_RESCAN, 0); // the first look at the MUSIC tab while the player is on starts the thread
    return g_count;
}
int music_scanned(void) {
    music_track_count();
    return __atomic_load_n(&g_scanned, __ATOMIC_ACQUIRE);
}
const char *music_track_name(int i) { return i >= 0 && i < g_count ? g_name[i] : ""; }
int music_current(void) { return g_current; }
int music_paused(void) { return g_paused; }
void music_play(int index) { post(CMD_PLAY, index); }
void music_next(void) { post(CMD_NEXT, 0); }
void music_previous(void) { post(CMD_PREVIOUS, 0); }
void music_pause_toggle(void) { g_paused = !g_paused; }
void music_stop(void) { post(CMD_STOP, 0); }
void music_rescan(void) { post(CMD_RESCAN, 0); }
int music_volume(void) {
    if (g_volume < 0) {
        int v = (int)cfg_value("music_volume", 60);
        g_volume = v < 0 ? 0 : v > 100 ? 100 : v;
    }
    return g_volume;
}
void music_volume_set(int pct) {
    g_volume = pct < 0 ? 0 : pct > 100 ? 100 : pct;
    cfg_value_set("music_volume", (float)g_volume);
}
int music_shuffle(void) { return g_shuffle; }
void music_shuffle_set(int on) { g_shuffle = on ? 1 : 0; }
void music_position(int *seconds, int *length) { *seconds = g_pos, *length = g_len; }

const char *music_status(void) {
    static char s[96];
    if (!music_enabled())
        return "off";
    if (!g_started)
        return "on, not started";
    if (g_error < 0)
        snprintf(s, sizeof(s), "no audio port (0x%08x)", (unsigned)g_error);
    else if (g_error)
        snprintf(s, sizeof(s), "a file could not be read (see the log)");
    else if (g_current < 0)
        snprintf(s, sizeof(s), "stopped, %d track(s)", g_count);
    else
        snprintf(s, sizeof(s), "%s", g_paused ? "paused" : "playing");
    return s;
}
