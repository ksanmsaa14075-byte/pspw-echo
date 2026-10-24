// SPDX-License-Identifier: GPL-3.0-or-later

// Proximity voice chat (ReSkate Extension/Multiplayer/Voice/voice_chat.cpp), on the system audio APIs instead of Steam voice and
// XAudio2: the microphone (sceAudioIn, 16 kHz mono) is read by a plugin thread and sent on the relay while someone speaks; another
// thread mixes the players' voices into one system audio port (sceAudioOut, 48 kHz mono), each at a volume from its distance. No game
// function is called from these threads. Config key `voice`; the menu switch lasts for this boot.
//
// Wire format: u8 'V', u8 0, u16 seq, then RS_VOICE_BLOCK samples s16 at 16 kHz (32 ms). Uncompressed: 32 KB/s while speaking.

#include "core/common.h"
#include "features/multiplayer/voice.h"

#include <math.h>
#include <orbis/AudioOut.h>
#include <orbis/UserService.h>

// libSceAudioIn (imported by the eboot); OpenOrbis declares these without prototypes.
int32_t sceAudioInOpen(int32_t user, uint32_t type, uint32_t index, uint32_t len, uint32_t freq, uint32_t param);
int32_t sceAudioInInput(int32_t handle, void *dest);
int32_t sceAudioInClose(int32_t handle);

#define RS_VOICE_RATE 16000
#define RS_VOICE_GRAIN 256                 // samples per sceAudioInInput (16 ms)
#define RS_VOICE_BLOCK (2 * RS_VOICE_GRAIN) // samples per datagram (32 ms)
#define RS_VOICE_PEERS 8
#define RS_VOICE_RING 16384                // samples per peer (about 1 s), power of two
#define RS_VOICE_START (2 * RS_VOICE_BLOCK) // buffered before a voice starts playing (64 ms of jitter)
#define RS_VOICE_OUT_GRAIN 768             // 48 kHz samples per sceAudioOutOutput = 256 of ours
#define RS_VOICE_GATE 350.0f               // RMS that opens the microphone gate (s16)
#define RS_VOICE_HANG_BLOCKS 10            // the gate stays open 320 ms after the voice falls under it

static volatile int g_on = -1, g_talking, g_mic_error, g_out_error, g_started;
static volatile uint32_t g_sent, g_received;

typedef struct {
    int16_t pcm[RS_VOICE_RING];
    volatile uint32_t head, tail; // written by the game thread (receive), read by the playback thread
    volatile int playing;
    volatile float gain;
    volatile uint64_t last_us;
} peer_voice;
static peer_voice g_peer[RS_VOICE_PEERS];

int voice_enabled(void) {
    if (g_on < 0)
        g_on = cfg_enabled("voice");
    return g_on;
}
void voice_set_enabled(int on) { g_on = on ? 1 : 0; }

static int in_session(void) { return voice_enabled() && online_state() == ONLINE_IN_SESSION; }

static void *mic_thread(void *arg) {
    (void)arg;
    int32_t handle = -1, user = -1, hang = 0;
    int16_t block[RS_VOICE_BLOCK];
    unsigned seq = 0;
    for (;;) {
        if (!in_session()) {
            if (handle >= 0)
                sceAudioInClose(handle), handle = -1, rs_log("OrbiSkate: voice: microphone closed");
            g_talking = 0;
            sceKernelUsleep(200000);
            continue;
        }
        if (handle < 0) {
            if (user < 0 && sceUserServiceGetInitialUser(&user) != 0)
                user = -1;
            handle = user < 0 ? -1 : sceAudioInOpen(user, 0 /* voice */, 0, RS_VOICE_GRAIN, RS_VOICE_RATE, 0 /* s16 mono */);
            if (handle < 0) {
                if (g_mic_error != handle)
                    rs_log("OrbiSkate: voice: no microphone (sceAudioInOpen 0x%08x), tried again every 5 s", (unsigned)handle);
                g_mic_error = handle;
                sceKernelUsleep(5000000);
                continue;
            }
            g_mic_error = 0;
            rs_log("OrbiSkate: voice: microphone open, handle %d", handle);
        }
        int bad = 0;
        for (int g = 0; g < 2 && !bad; g++)
            bad = sceAudioInInput(handle, block + g * RS_VOICE_GRAIN) < 0;
        if (bad) {
            rs_log("OrbiSkate: voice: microphone read failed, reopened");
            sceAudioInClose(handle), handle = -1;
            continue;
        }
        double sum = 0;
        for (int i = 0; i < RS_VOICE_BLOCK; i++)
            sum += (double)block[i] * block[i];
        // ponytail: an energy gate, no echo cancelling or noise suppression; a headset keeps the speakers out of the microphone
        hang = sqrt(sum / RS_VOICE_BLOCK) > RS_VOICE_GATE ? RS_VOICE_HANG_BLOCKS : hang > 0 ? hang - 1 : 0;
        g_talking = hang > 0;
        if (!hang)
            continue;
        uint8_t d[4 + sizeof(block)];
        d[0] = RS_VOICE_MAGIC, d[1] = 0, d[2] = (uint8_t)seq, d[3] = (uint8_t)(seq >> 8);
        seq++;
        memcpy(d + 4, block, sizeof(block));
        if (online_send(ONLINE_BROADCAST, d, sizeof(d)) > 0)
            g_sent++;
    }
    return NULL;
}

static void *speaker_thread(void *arg) {
    (void)arg;
    int32_t port = -1;
    int16_t out[RS_VOICE_OUT_GRAIN];
    for (;;) {
        if (!in_session()) {
            if (port >= 0)
                sceAudioOutClose(port), port = -1;
            for (int s = 0; s < RS_VOICE_PEERS; s++)
                g_peer[s].tail = g_peer[s].head, g_peer[s].playing = 0;
            sceKernelUsleep(200000);
            continue;
        }
        if (port < 0) {
            port = sceAudioOutOpen(255 /* system user */, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0, RS_VOICE_OUT_GRAIN, 48000,
                                   ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_MONO);
            if (port < 0) {
                if (g_out_error != port)
                    rs_log("OrbiSkate: voice: no audio port (sceAudioOutOpen 0x%08x), tried again every 5 s", (unsigned)port);
                g_out_error = port;
                sceKernelUsleep(5000000);
                continue;
            }
            g_out_error = 0;
            rs_log("OrbiSkate: voice: audio port %d open", port);
        }
        float mix[RS_VOICE_OUT_GRAIN / 3 + 1];
        memset(mix, 0, sizeof(mix));
        for (int s = 0; s < RS_VOICE_PEERS; s++) {
            peer_voice *p = &g_peer[s];
            uint32_t have = p->head - p->tail;
            if (!p->playing && have >= RS_VOICE_START)
                p->playing = 1;
            if (!p->playing)
                continue;
            if (have < RS_VOICE_OUT_GRAIN / 3) { // ran dry: wait for a new start
                p->playing = 0;
                continue;
            }
            float gain = p->gain;
            for (int i = 0; i < RS_VOICE_OUT_GRAIN / 3; i++)
                mix[i] += (float)p->pcm[(p->tail + (uint32_t)i) & (RS_VOICE_RING - 1)] * gain;
            mix[RS_VOICE_OUT_GRAIN / 3] += have > RS_VOICE_OUT_GRAIN / 3
                                               ? (float)p->pcm[(p->tail + RS_VOICE_OUT_GRAIN / 3) & (RS_VOICE_RING - 1)] * gain
                                               : 0.0f;
            __atomic_store_n(&p->tail, p->tail + RS_VOICE_OUT_GRAIN / 3, __ATOMIC_RELEASE);
        }
        // 16 kHz to 48 kHz, linear
        for (int i = 0; i < RS_VOICE_OUT_GRAIN; i++) {
            float a = mix[i / 3], b = mix[i / 3 + 1], v = a + (b - a) * (float)(i % 3) / 3.0f;
            out[i] = (int16_t)(v > 32767.f ? 32767 : v < -32768.f ? -32768 : (int)v);
        }
        if (sceAudioOutOutput(port, out) < 0) { // blocks until the previous grain played: paces the thread
            rs_log("OrbiSkate: voice: audio output failed, port reopened");
            sceAudioOutClose(port), port = -1;
        }
    }
    return NULL;
}

void voice_receive(int slot, const uint8_t *d, size_t len) {
    if (!in_session() || slot < 0 || slot >= RS_VOICE_PEERS || len != 4 + RS_VOICE_BLOCK * 2)
        return;
    peer_voice *p = &g_peer[slot];
    uint32_t head = p->head;
    if (head - p->tail + RS_VOICE_BLOCK > RS_VOICE_RING)
        return; // more than a second behind: dropped
    const int16_t *pcm = (const int16_t *)(const void *)(d + 4);
    for (int i = 0; i < RS_VOICE_BLOCK; i++)
        p->pcm[(head + (uint32_t)i) & (RS_VOICE_RING - 1)] = pcm[i];
    __atomic_store_n(&p->head, head + RS_VOICE_BLOCK, __ATOMIC_RELEASE);
    p->last_us = sceKernelGetProcessTime();
    g_received++;
}

void voice_tick(void) {
    if (!in_session())
        return;
    if (!g_started) {
        g_started = 1;
        if (!rs_thread_start(mic_thread, NULL, 64 * 1024, "OrbiSkateMic") ||
            !rs_thread_start(speaker_thread, NULL, 64 * 1024, "OrbiSkateVoice"))
            rs_log("OrbiSkate: voice: thread start failed");
    }
    // Volume from the distance to the local skater (ReSkate's proximity voice): full within 10 m, silent past 60 m.
    // ponytail: linear fade, no panning
    float me[16];
    int have_me = pose_sync_local_root(me);
    for (int s = 0; s < RS_VOICE_PEERS; s++) {
        float pos[3], gain = 1.0f;
        if (have_me && pose_sync_peer_position(s, pos)) {
            float dx = pos[0] - me[12], dy = pos[1] - me[13], dz = pos[2] - me[14], d = sqrtf(dx * dx + dy * dy + dz * dz);
            gain = d <= 10.0f ? 1.0f : d >= 60.0f ? 0.0f : 1.0f - (d - 10.0f) / 50.0f;
        }
        g_peer[s].gain = gain;
    }
}

const char *voice_status(void) {
    static char s[96];
    if (!voice_enabled())
        return "off";
    if (online_state() != ONLINE_IN_SESSION)
        return "on, waiting for a session";
    if (g_mic_error)
        snprintf(s, sizeof(s), "no microphone (0x%08x)", (unsigned)g_mic_error);
    else if (g_out_error)
        snprintf(s, sizeof(s), "no audio port (0x%08x)", (unsigned)g_out_error);
    else
        snprintf(s, sizeof(s), "%s, %u sent, %u received", g_talking ? "talking" : "listening", g_sent, g_received);
    return s;
}

int voice_peer_talking(int slot) {
    return slot >= 0 && slot < RS_VOICE_PEERS && sceKernelGetProcessTime() - g_peer[slot].last_us < 300000u;
}
