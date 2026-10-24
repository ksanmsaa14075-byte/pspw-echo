// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#if defined(ADDR_MP_SKATER_COMPONENT_VTABLE)

// Pose wire format (ReSkate's pose_codec idea: both ends keep the rounded integers, so a chain of differences never drifts).
// One datagram: u8 'P', u8 flags (1 key, 2 root, 4 last part), u16 pose seq, u16 entry count, [64 B root matrix], entries.
// Entry: u16 bone, u8 (largest component | 4 if a position follows), i16 rotation[3] (smallest three, 32 steps of the 16-bit form),
// [i32 position[3] in mm]. A key pose holds every bone and is sent every RS_POSE_KEY_EVERY poses; the other poses only the bones that
// changed. Datagrams are unordered and may be lost: a lost part leaves its bones stale until the next key pose (about a second).
#define RS_POSE_MAGIC 'P'
#define RS_POSE_BONES 395 // the measured skeleton (notes/re/multiplayer_skater_anim_update.md); any other count is refused
#define RS_POSE_PERIOD_US 50000u
#define RS_POSE_KEY_EVERY 20
#define RS_POSE_MTU 1400
#define RS_POSE_PEERS 8
#define RS_ROT_SHIFT 5
#define RS_ROT_SCALE 46339.5358f
#define RS_POS_LIMIT 1000000000

typedef struct {
    int16_t r[3];
    uint8_t largest;
    int32_t p[3];
} qbone;

static int iround(float v) { return v >= 0 ? (int)(v + 0.5f) : -(int)(-v + 0.5f); }
static int32_t clampi(int64_t v, int32_t lim) { return v > lim ? lim : v < -lim ? -lim : (int32_t)v; }

// bone memory: float scale[4], rotation xyzw[4], position[4]
static void quantize(const float *bone, qbone *q) {
    const float *rot = bone + 4, *pos = bone + 8;
    unsigned largest = 0;
    float norm = 0;
    for (unsigned i = 0; i < 4; i++) {
        norm += rot[i] * rot[i];
        if ((rot[i] < 0 ? -rot[i] : rot[i]) > (rot[largest] < 0 ? -rot[largest] : rot[largest]))
            largest = i;
    }
    float factor = norm > 0.f && norm < 1e30f ? (rot[largest] < 0 ? -1.f : 1.f) * RS_ROT_SCALE / __builtin_sqrtf(norm) : 0.f;
    int most = 32767 >> RS_ROT_SHIFT, out = 0;
    q->largest = (uint8_t)largest;
    for (unsigned i = 0; i < 4; i++)
        if (i != largest) {
            int v = iround(rot[i] * factor / (float)(1u << RS_ROT_SHIFT));
            q->r[out++] = (int16_t)(v > most ? most : v < -most ? -most : v);
        }
    for (unsigned i = 0; i < 3; i++) {
        double mm = (double)pos[i] * 1000.0;
        q->p[i] = pos[i] == pos[i] ? clampi((int64_t)(mm >= 0 ? mm + 0.5 : mm - 0.5), RS_POS_LIMIT) : 0;
    }
}

static void restore(const qbone *q, float *bone) {
    float *rot = bone + 4, *pos = bone + 8;
    float step = (float)(1u << RS_ROT_SHIFT) / RS_ROT_SCALE, sum = 0;
    for (unsigned i = 0, in = 0; i < 4; i++) {
        if (i == q->largest)
            continue;
        rot[i] = (float)q->r[in++] * step;
        sum += rot[i] * rot[i];
    }
    rot[q->largest & 3] = __builtin_sqrtf(sum < 1.f ? 1.f - sum : 0.f);
    for (unsigned i = 0; i < 3; i++)
        pos[i] = (float)((double)q->p[i] / 1000.0);
}

static int same_rot(const qbone *a, const qbone *b) {
    return a->largest == b->largest && a->r[0] == b->r[0] && a->r[1] == b->r[1] && a->r[2] == b->r[2];
}
static int same_pos(const qbone *a, const qbone *b) { return a->p[0] == b->p[0] && a->p[1] == b->p[1] && a->p[2] == b->p[2]; }

static void put16(uint8_t *d, unsigned v) { d[0] = (uint8_t)v; d[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *d, uint32_t v) { put16(d, v & 0xffff); put16(d + 2, v >> 16); }
static unsigned get16(const uint8_t *d) { return d[0] | (unsigned)d[1] << 8; }
static uint32_t get32(const uint8_t *d) { return get16(d) | (uint32_t)get16(d + 2) << 16; }

typedef struct {
    uint8_t d[RS_POSE_MTU + 32];
    unsigned n, at, part, seq;
    int key;
    const float *root;
    void (*emit)(const uint8_t *, size_t, void *);
    void *ctx;
} enc;

static void flush_part(enc *e, int last) {
    int root = e->part == 0 && e->root;
    e->d[0] = RS_POSE_MAGIC, e->d[1] = (uint8_t)((e->key ? 1 : 0) | (root ? 2 : 0) | (last ? 4 : 0));
    put16(e->d + 2, e->seq), put16(e->d + 4, e->n);
    if (root)
        memcpy(e->d + 6, e->root, 64);
    e->emit(e->d, e->at, e->ctx);
    e->part++, e->n = 0, e->at = 6;
}

// Encodes `cur` against `ref` (updated to what was sent) and hands each datagram to emit(). The last part is always sent, even empty.
static void encode_pose(const qbone *cur, qbone *ref, int key, const float *root, unsigned seq, void (*emit)(const uint8_t *, size_t, void *),
                        void *ctx) {
    enc e = {.at = 6, .seq = seq, .key = key, .root = root, .emit = emit, .ctx = ctx};
    if (root)
        e.at += 64; // part 0 carries the root matrix
    for (unsigned i = 0; i < RS_POSE_BONES; i++) {
        int rot = key || !same_rot(&cur[i], &ref[i]), pos = key || !same_pos(&cur[i], &ref[i]);
        if (!rot && !pos)
            continue;
        if (e.at + 21 > RS_POSE_MTU) {
            flush_part(&e, 0);
        }
        uint8_t *d = e.d + e.at;
        put16(d, i), d[2] = cur[i].largest | (pos ? 4 : 0);
        memcpy(d + 3, cur[i].r, 6);
        e.at += 9;
        if (pos) {
            for (unsigned k = 0; k < 3; k++)
                put32(d + 9 + 4 * k, (uint32_t)cur[i].p[k]);
            e.at += 12;
        }
        ref[i] = cur[i];
        e.n++;
    }
    flush_part(&e, 1);
}

// Applies one datagram to `state`; returns the entries applied, -1 if malformed.
static int decode_part(const uint8_t *d, size_t len, qbone *state, float *root, int *flags, unsigned *seq) {
    if (len < 6 || d[0] != RS_POSE_MAGIC)
        return -1;
    unsigned n = get16(d + 4), at = 6;
    *flags = d[1], *seq = get16(d + 2);
    if (d[1] & 2) {
        if (len < at + 64)
            return -1;
        if (root)
            memcpy(root, d + at, 64);
        at += 64;
    }
    for (unsigned e = 0; e < n; e++) {
        if (len < at + 9)
            return -1;
        unsigned bone = get16(d + at);
        int pos = d[at + 2] & 4;
        if (bone >= RS_POSE_BONES || len < at + 9 + (pos ? 12u : 0u))
            return -1;
        qbone *q = &state[bone];
        q->largest = d[at + 2] & 3;
        memcpy(q->r, d + at + 3, 6);
        at += 9;
        if (pos) {
            for (unsigned k = 0; k < 3; k++)
                q->p[k] = (int32_t)get32(d + at + 4 * k);
            at += 12;
        }
    }
    return (int)n;
}

// ---- self check: key pose and a delta, through the real encoder and decoder, must give identical rounded bones ----
typedef struct {
    qbone *state;
    float root[16];
    int parts, bad;
} check_ctx;
static void check_emit(const uint8_t *d, size_t len, void *c) {
    check_ctx *k = c;
    int flags;
    unsigned seq;
    k->parts++;
    if (decode_part(d, len, k->state, k->root, &flags, &seq) < 0)
        k->bad++;
}
static void self_check(void) {
    static qbone cur[RS_POSE_BONES], ref[RS_POSE_BONES], rx[RS_POSE_BONES];
    float bone[12] = {1, 1, 1, 0, 0.1f, -0.7f, 0.05f, 0.7f, 1.5f, -2.25f, 3.125f, 0};
    float root[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 5, 6, 7, 0};
    for (unsigned i = 0; i < RS_POSE_BONES; i++) {
        bone[4] = 0.001f * (float)i, bone[8] = 0.01f * (float)i - 1.f;
        quantize(bone, &cur[i]);
    }
    check_ctx c = {.state = rx};
    encode_pose(cur, ref, 1, root, 1, check_emit, &c);
    int key_parts = c.parts, ok = !c.bad && memcmp(cur, rx, sizeof(cur)) == 0 && c.root[12] == 5.f;
    cur[7].r[1] += 3, cur[200].p[2] += 40, cur[394].largest = 1;
    c.parts = 0;
    encode_pose(cur, ref, 0, root, 2, check_emit, &c);
    ok = ok && !c.bad && c.parts == 1 && memcmp(cur, rx, sizeof(cur)) == 0;
    float back[12], dz = 0;
    restore(&cur[200], back);
    dz = back[10] - 3.165f;
    ok = ok && dz < 0.001f && dz > -0.001f;
    rs_log("OrbiSkate: pose sync: codec self check %s (key pose in %d parts)", ok ? "ok" : "FAILED", key_parts);
}

// ---- local skater: the component the game gave a physics core to ----
static int sync_on(void) {
    static int on = -1;
    if (on < 0)
        on = cfg_enabled("mp_sync");
    return on;
}

static uint64_t g_local;
static qbone g_cur[RS_POSE_BONES], g_ref[RS_POSE_BONES];
static unsigned g_seq, g_key_in;
static uint32_t g_sent_datagrams, g_sent_bytes, g_sent_poses, g_blocked;
// why capture did not send, per 5 s window: local component calls, other components, local core lost, not in session, no peer, throttled
static uint32_t g_x_local, g_x_other, g_x_nocore, g_x_state, g_x_nopeer, g_x_wait;

static uint64_t rd64(uint64_t a) {
    uint64_t v = 0;
    if (readable(a, 8, NULL, NULL))
        v = *(const volatile uint64_t *)a;
    return v;
}
static uint32_t rd32(uint64_t a) {
    uint32_t v = 0;
    if (readable(a, 4, NULL, NULL))
        v = *(const volatile uint32_t *)a;
    return v;
}

// Pose buffer of a skater component, the way rs_skater_anim_update finds it (notes/re/multiplayer_skater_anim_update.md). 0 if unreadable.
uint64_t pose_sync_buffer(uint64_t comp) {
    uint64_t holder = rd64(comp + 0xa8), rig = rd64(holder + 0x78), header = rd64(rig + 0x20);
    if (!holder || !rig || !header)
        return 0;
    uint64_t tagged = rd64(header + 0x10);
    int64_t value = (int64_t)(tagged << 4) >> 4;
    uint64_t table = (tagged >> 60) ? header + 0x10 + (uint64_t)value : (uint64_t)value;
    int32_t index = (int32_t)rd32(table);
    uint32_t offset = rd32(table - 32 * (int64_t)index + 40);
    uint32_t start = rd32(header + 0x1c) & 0xffff;
    uint64_t buffer = start ? header + start + offset : offset;
    return buffer && readable(buffer, 0x30ull * RS_POSE_BONES, NULL, NULL) ? buffer : 0;
}

static unsigned bone_count(uint64_t comp) {
    uint64_t def = rd64(rd64(rd64(comp + 0xa8) + 0x78) + 0x18), fn = rd64(rd64(def) + 0x90);
    return def && fn >= g_base && fn < g_seg_end ? (unsigned)((uint64_t (*)(uint64_t))fn)(def) : 0;
}

static void send_emit(const uint8_t *d, size_t len, void *ctx) {
    (void)ctx;
    if (online_send(ONLINE_BROADCAST, d, len) > 0) {
        g_sent_datagrams++;
        g_sent_bytes += (uint32_t)len;
    }
}

static int any_peer(void) {
    for (int s = 0; s < 16; s++)
        if (s != online_slot() && online_peer_present(s))
            return 1;
    return 0;
}

void pose_sync_capture(uint64_t comp) {
    static int checked;
    static uint64_t next_us;
    if (!sync_on() || !comp)
        return;
    if (!checked) {
        checked = 1;
        self_check();
    }
    // the local skater: the component the game built a physics core for (only it gets one, notes/re/multiplayer_00_plan.md section 7)
    if (!rd64(comp + 0x78)) {
        comp == g_local ? g_x_nocore++ : g_x_other++;
        return;
    }
    if (comp != g_local) {
        if (g_local && rd64(g_local + 0x78)) {
            g_x_other++;
            return; // another component already is the local skater
        }
        if (rd64(comp) != g_base + ADDR_MP_SKATER_COMPONENT_VTABLE)
            return;
        unsigned n = bone_count(comp);
        rs_log("OrbiSkate: [+%lu ms] pose sync: local skater component %p, %u bones%s", elapsed_ms(), (void *)comp, n,
               n == RS_POSE_BONES ? "" : " (refused)");
        if (n != RS_POSE_BONES)
            return;
        g_local = comp, g_key_in = 0;
    }
    g_x_local++;
    uint64_t now = sceKernelGetProcessTime();
    if (online_state() != ONLINE_IN_SESSION) {
        g_x_state++;
        return;
    }
    if (!any_peer()) {
        g_x_nopeer++;
        return;
    }
    if (now < next_us) {
        g_x_wait++;
        return;
    }
    // fixed schedule, so a hook slower than the period still averages the target rate (no burst after a long gap)
    next_us = now > next_us + RS_POSE_PERIOD_US ? now + RS_POSE_PERIOD_US : next_us + RS_POSE_PERIOD_US;
    uint64_t buf = pose_sync_buffer(comp), coll = rd64(comp + 0x18); // [comp+0x18] is the entity's collection, [collection] the entity
    if (!buf || !coll || !rd64(coll)) {
        g_blocked++;
        return;
    }
    uint8_t first = (uint8_t)rd32(coll + 9), extra = (uint8_t)rd32(coll + 0xa);
    uint64_t m = coll + 0x10 + (uint64_t)(first + 2 * extra) * 0x20;
    float root[16];
    if (!readable(m, 64, NULL, NULL))
        return;
    memcpy(root, (const void *)m, 64);
    for (unsigned i = 0; i < RS_POSE_BONES; i++)
        quantize((const float *)(buf + 0x30ull * i), &g_cur[i]);
    int key = g_key_in-- == 0;
    if (key)
        g_key_in = RS_POSE_KEY_EVERY - 1;
    encode_pose(g_cur, g_ref, key, root, g_seq++ & 0xffff, send_emit, NULL);
    g_sent_poses++;
}

// ---- received poses ----
typedef struct {
    qbone state[RS_POSE_BONES];
    float root[16];
    uint32_t datagrams, bad, entries, gaps;
    int last_seq;
} rx_peer;
static rx_peer g_rx[RS_POSE_PEERS];

void pose_sync_tick(void) {
    static uint64_t log_us;
    static uint32_t rx_datagrams, rx_bytes, rx_other, rx_bad;
    if (!sync_on())
        return;
    uint8_t buf[1500];
    int src;
    for (int i = 0, n; i < 64 && (n = online_recv(&src, buf, sizeof(buf))) > 0; i++) {
        rx_datagrams++, rx_bytes += (uint32_t)n;
        if (src < 0 || src >= RS_POSE_PEERS || buf[0] != RS_POSE_MAGIC) {
            rx_other++;
            continue;
        }
        rx_peer *p = &g_rx[src];
        int flags, e;
        unsigned seq;
        if ((e = decode_part(buf, (size_t)n, p->state, p->root, &flags, &seq)) < 0) {
            p->bad++, rx_bad++;
            continue;
        }
        p->datagrams++, p->entries += (uint32_t)e;
        if (p->datagrams > 1 && (int)seq != p->last_seq && (int)seq != (int)((p->last_seq + 1) & 0xffff))
            p->gaps++;
        p->last_seq = (int)seq;
    }
    uint64_t now = sceKernelGetProcessTime();
    if (now - log_us < 5000000u)
        return;
    log_us = now;
    if (g_sent_poses || rx_datagrams || g_blocked)
        rs_log("OrbiSkate: [+%lu ms] pose sync: sent %u poses %u datagrams %u B; received %u datagrams %u B (%u bad, %u not ours); local %p, %u blocked",
               elapsed_ms(), g_sent_poses, g_sent_datagrams, g_sent_bytes, rx_datagrams, rx_bytes, rx_bad, rx_other, (void *)g_local, g_blocked);
    for (int s = 0; s < RS_POSE_PEERS; s++)
        if (g_rx[s].datagrams)
            rs_log("OrbiSkate: pose sync:   slot %d: %u datagrams, %u entries, %u seq gaps, %u bad, root %.2f %.2f %.2f", s, g_rx[s].datagrams,
                   g_rx[s].entries, g_rx[s].gaps, g_rx[s].bad, g_rx[s].root[12], g_rx[s].root[13], g_rx[s].root[14]);
    rs_log("OrbiSkate: pose sync: capture local %u, other %u, core lost %u, not in session %u, no peer %u, waiting %u", g_x_local, g_x_other,
           g_x_nocore, g_x_state, g_x_nopeer, g_x_wait);
    g_x_local = g_x_other = g_x_nocore = g_x_state = g_x_nopeer = g_x_wait = 0;
    g_blocked = g_sent_poses = g_sent_datagrams = g_sent_bytes = rx_datagrams = rx_bytes = rx_other = rx_bad = 0;
    for (int s = 0; s < RS_POSE_PEERS; s++)
        g_rx[s].datagrams = g_rx[s].entries = g_rx[s].gaps = g_rx[s].bad = 0;
}
#else
void pose_sync_capture(uint64_t component) { (void)component; }
void pose_sync_tick(void) {}
uint64_t pose_sync_buffer(uint64_t component) { (void)component; return 0; }
#endif
