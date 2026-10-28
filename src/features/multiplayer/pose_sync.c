// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/multiplayer/remote_board.h"
#include "features/multiplayer/remote_cosmetics.h"
#include "features/multiplayer/session_objects.h"
#include "features/multiplayer/voice.h"
#include "features/online/chat.h"
#include "features/online/reliable.h"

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
static unsigned encode_pose(const qbone *cur, qbone *ref, int key, const float *root, unsigned seq,
                            void (*emit)(const uint8_t *, size_t, void *), void *ctx) {
    unsigned total = 0;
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
        e.n++, total++;
    }
    flush_part(&e, 1);
    return total;
}

// Applies one datagram to `state`; returns the entries applied, -1 if malformed.
// `seen` (may be NULL): per-bone "received once" marks, `*known` counts them.
static int decode_part(const uint8_t *d, size_t len, qbone *state, float *root, int *flags, unsigned *seq, uint8_t *seen,
                       unsigned *known) {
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
        if (seen && !seen[bone])
            seen[bone] = 1, (*known)++;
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
    if (decode_part(d, len, k->state, k->root, &flags, &seq, NULL, NULL) < 0)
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
static uint64_t g_local_seen;               // last animation of the local skater (process time, us)
static uint32_t g_delta_poses, g_delta_bones; // delta poses sent and the bones they carried, per 5 s window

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
uint64_t pose_sync_buffer(uint64_t comp) { return pose_sync_holder_buffer(rd64(comp + 0xa8), RS_POSE_BONES); }

uint64_t pose_sync_holder_buffer(uint64_t holder, unsigned bones) {
    uint64_t rig = rd64(holder + 0x78), header = rd64(rig + 0x20);
    if (!holder || !rig || !header)
        return 0;
    uint64_t tagged = rd64(header + 0x10);
    int64_t value = (int64_t)(tagged << 4) >> 4;
    uint64_t table = (tagged >> 60) ? header + 0x10 + (uint64_t)value : (uint64_t)value;
    int32_t index = (int32_t)rd32(table);
    uint32_t offset = rd32(table - 32 * (int64_t)index + 40);
    uint32_t start = rd32(header + 0x1c) & 0xffff;
    uint64_t buffer = start ? header + start + offset : offset;
    return buffer && readable(buffer, 0x30ull * bones, NULL, NULL) ? buffer : 0;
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
    uint64_t seen_now = sceKernelGetProcessTime();
    if (comp != g_local) {
        // another component already is the local skater, unless it stopped being animated: after a travel its memory still
        // reads as a skater with a core, the new level's skater would be refused for good (runs of 2026-10-24)
        if (g_local && rd64(g_local + 0x78) && seen_now - g_local_seen < 1000000u) {
            g_x_other++;
            return;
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
    g_local_seen = seen_now;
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
    unsigned bones = encode_pose(g_cur, g_ref, key, root, g_seq & 0xffff, send_emit, NULL);
    if (!key)
        g_delta_poses++, g_delta_bones += bones;
    remote_board_send(comp, g_seq++ & 0xffff);
    g_sent_poses++;
}


// ---- received poses ----
typedef struct {
    qbone state[RS_POSE_BONES];
    float root[16];
    uint8_t seen[RS_POSE_BONES]; // bones received at least once since the peer (re)appeared
    unsigned known, has_root;
    uint32_t datagrams, bad, entries, gaps;
    int last_seq;
} rx_peer;
static rx_peer g_rx[RS_POSE_PEERS];

// ---- remote skaters (S3/S4 of notes/re/multiplayer_00_plan.md, ReSkate native_skater_spawn.cpp; notes/re/multiplayer_remote_spawn.md) ----
// One skater entity per present peer, made the way the game makes its own skaters (rs_skater_source_spawn): the blueprint, parent bus and
// params of the local skater's creation (seen by the entity_create_core probe hook), a fresh descriptor at the peer's root, the init pair,
// rs_entity_place_notify, the appearance request. No physics core (d3 stays 1, cf = 1 as the game's own puppets). Spawned and destroyed
// from the client tick only; the animation hook (after the native evaluation, as ReSkate) places the entity at the received root and
// writes the received rotations and positions into its pose buffer (scales are not sent: the native ones stay).
#if defined(ADDR_MP_ENTITY_INIT_DATA_VTABLE)
typedef struct {
    uint64_t entity, parent, params[6];
} creation;
static creation g_made[8];
static volatile unsigned g_made_n;
static volatile int g_spawning; // our own creations are not the game's

static uint64_t local_entity(void);

// The game makes more skaters than the ring holds (its own puppets: 16 distinct animated components in the logs): the next slot is never the
// local skater's, whose creation every remote skater is made from (a peer joining after 8 other creations was "not seen", user logs 2026-10-28).
void pose_sync_note_creation(uint64_t entity, uint64_t desc, const uint64_t *params) {
    if (g_spawning)
        return;
    uint64_t le = local_entity();
    unsigned n = __sync_fetch_and_add(&g_made_n, 1);
    for (int i = 0; i < 8 && g_made[n & 7].entity == le && le; i++)
        n = __sync_fetch_and_add(&g_made_n, 1);
    creation *c = &g_made[n & 7];
    c->entity = 0;
    c->parent = rd64(desc + 0x10);
    for (int i = 0; i < 6; i++)
        c->params[i] = rd64((uint64_t)(params + i));
    c->entity = entity;
}

enum { REMOTE_NONE, REMOTE_SHOWN, REMOTE_FAILED };
typedef struct {
    volatile uint64_t comp; // read by the animation hook (any thread): 0 = nothing to drive
    uint64_t entity, context, local;
    void (*place)(uint64_t, const float *);
    int state, bones_ok;
    uint32_t applied;
    volatile uint64_t seen_us; // last call of the animation hook for this remote's component (process time)
    char why[96];
} remote;
static remote g_remote[RS_POSE_PEERS];

static int remote_on(void) {
    static int on = -1;
    if (on < 0)
        on = cfg_enabled("mp_remote");
    return on;
}
static uint8_t rd8(uint64_t a) {
    uint8_t v = 0;
    if (readable(a, 1, NULL, NULL))
        v = *(const volatile uint8_t *)a;
    return v;
}
static int code(uint64_t p) { return p >= g_base && p < g_seg_end; }

// Components of an entity: collection [E+0x70], count byte +8, entries +0x10 + i*0x20 (u16 type, component at +0x10).
static uint64_t find_component(uint64_t entity, uint64_t vtable, uint32_t type_range) {
    uint64_t coll = rd64(entity + 0x70);
    if (!coll || rd64(coll) != entity)
        return 0;
    unsigned n = rd8(coll + 8), lo = type_range & 0xffff, hi = type_range >> 16;
    for (unsigned i = 0; i < n; i++) {
        uint64_t entry = coll + 0x10 + 0x20ull * i, comp = rd64(entry + 0x10);
        if (!comp)
            continue;
        if (vtable ? rd64(comp) == vtable : (uint16_t)(rd32(entry) - lo) <= (uint16_t)(hi - lo))
            return comp;
    }
    return 0;
}

static uint64_t local_entity(void) {
    return g_local && rd64(g_local + 0x78) ? rd64(rd64(g_local + 0x18)) : 0;
}

typedef void *(*desc_init_fn)(uint64_t, void *, uint64_t, uint64_t);
typedef uint64_t *(*create_fn)(uint64_t *, void *, const uint64_t *);
typedef void (*ptr_fn)(uint64_t);
typedef void (*place_notify_fn)(uint64_t, const float *, uint64_t, int);
typedef void (*flag_fn)(uint64_t, const uint8_t *, int);
typedef void (*init_fn)(uint64_t, void *);

// Appearance (ReSkate initialize_appearance, PS4 offsets of rs_skater_source_apply_appearance): enabled +0x108, mode 1 at +0x12c,
// dirty +0x102 / +0x105, flag through [+0x118]. Same customization class as `local`'s, or nothing is written. Returns the component.
uint64_t pose_sync_request_appearance(uint64_t e, uint64_t local) {
    uint32_t range = rd32(g_base + ADDR_MP_CUSTOMIZATION_TYPE_RANGE);
    uint64_t cust = find_component(e, 0, range), mine = find_component(local, 0, range);
    flag_fn flag_set = (flag_fn)checked_function("customization_flag_set");
    if (flag_set && cust && mine && cust != mine && rd64(cust) == rd64(mine) && code(rd64(cust)) && rd64(rd64(cust + 0x18)) == e) {
        static const uint8_t one = 1;
        *(volatile uint8_t *)(cust + 0x108) = 1;
        *(volatile uint32_t *)(cust + 0x12c) = 1;
        *(volatile uint8_t *)(cust + 0x102) = 1;
        *(volatile uint8_t *)(cust + 0x105) = 1;
        if (rd64(cust + 0x118))
            flag_set(rd64(cust + 0x118), &one, 1);
        return cust;
    }
    rs_log("OrbiSkate: remote actor:   appearance not requested (customization %p, local %p)", (void *)cust, (void *)mine);
    return 0;
}

// Returns NULL once shown, else why not (the entity, if one was made, is left to the level: nothing half-made is destroyed).
static const char *spawn(remote *r, const float *root) {
    uint64_t le = local_entity(), ctx = rd64(le + 0x20);
    if (!le || !ctx)
        return "no local skater";
    const creation *src = NULL;
    for (int i = 0; i < 8; i++)
        if (g_made[i].entity == le)
            src = &g_made[i];
    if (!src)
        return "the local skater's creation was not seen (mp_probe_create)";
    if (!src->parent || rd64(src->parent + 0x20) != ctx || !rd64(src->params[0] + 8))
        return "the local skater's blueprint or parent bus changed";
    desc_init_fn desc_init = (desc_init_fn)checked_function("entity_descriptor_init");
    create_fn create = (create_fn)checked_function("entity_create");
    ptr_fn release = (ptr_fn)checked_function("bus_release"), desc_destroy = (ptr_fn)checked_function("entity_descriptor_base_destroy");
    place_notify_fn place_notify = (place_notify_fn)checked_function("entity_place_notify");
    if (!desc_init || !create || !release || !desc_destroy || !place_notify)
        return "a function's bytes differ (see the MISMATCH line)";

    // rs_entity_descriptor_init(_, desc, id 0, parent): identity transform at +0x40, +0x38 = 0xff (local, unassociated: the game's
    // own puppets and ReSkate), +0x151 = 0, +0x158 = 0 (no creation list).
    uint8_t desc[0x190] __attribute__((aligned(32))) = {0};
    desc_init(0, desc, 0, src->parent);
    memcpy(desc + 0x40, root, 64);
    *(uint32_t *)(desc + 0x38) = 0xff, desc[0x151] = 0, *(uint64_t *)(desc + 0x158) = 0;
    uint64_t params[6], result[3] = {0};
    memcpy(params, src->params, sizeof(params)); // {blueprint, 0, 0, bus manager, 0, 0} as the game passed them
    g_spawning = 1;
    create(result, desc, params);
    g_spawning = 0;
    if (result[1])
        release(result[1]);
    desc_destroy((uint64_t)(desc + 0x10));
    uint64_t e = result[0];
    rs_log("OrbiSkate: [+%lu ms] remote skater: created entity %p (vtable %s), parent %p, blueprint %p", elapsed_ms(), (void *)e,
           rd64(e) == g_base + ADDR_MP_SKATER_ENTITY_VTABLE ? "skater" : "OTHER", (void *)src->parent, (void *)params[0]);
    if (!e || e == le)
        return "the game made no entity";
    if (rd64(e) != g_base + ADDR_MP_SKATER_ENTITY_VTABLE || rd64(e + 0x20) != ctx || rd64(e + 0xf8))
        return "the new entity is not an unowned skater";
    uint64_t comp = find_component(e, g_base + ADDR_MP_SKATER_COMPONENT_VTABLE, 0);
    if (!comp || rd64(comp + 0x78) || rd8(comp + 0xd3) != 1)
        return "no skater component, or it has physics";
    *(volatile uint8_t *)(comp + 0xcf) = 1; // before the init pair, as ReSkate's c7 (the game writes it just after)

    // The init pair (rs_skater_source_spawn): EntityInitData {vtable, 0..., +0x28 = [context + u32 global], +0x2c = u16 1}.
    uint64_t flags = rd64(e + 0x28), vt = rd64(e);
    if (!(flags & 8)) {
        uint8_t id[0x40] __attribute__((aligned(16))) = {0};
        *(uint64_t *)id = g_base + ADDR_MP_ENTITY_INIT_DATA_VTABLE;
        *(uint32_t *)(id + 0x28) = rd32(ctx + rd32(g_base + ADDR_MP_CONTEXT_INIT_OFFSET));
        *(uint16_t *)(id + 0x2c) = 1;
        uint64_t a = rd64(vt + 0x90), b = rd64(vt + 0xd0), c = rd64(vt + 0xa8);
        if (!(flags & 0x40) ? !code(a) || !code(b) : !code(c))
            return "init slots outside the game";
        if (!(flags & 0x40))
            ((init_fn)a)(e, id), ((init_fn)b)(e, id);
        else
            ((init_fn)c)(e, id);
    }
    place_notify(e, root, 0, 1);
    uint64_t place = rd64(vt + 0x178);
    rs_log("OrbiSkate: remote skater:   component %p, flags +28 %08x, [e+618] %s, core %p, cf %u d3 %u, holder %p", (void *)comp,
           rd32(e + 0x28), rd64(e + 0x618) == comp ? "= component" : "differs", (void *)rd64(comp + 0x78), rd8(comp + 0xcf),
           rd8(comp + 0xd3), (void *)rd64(comp + 0xa8));
    if (!(rd32(e + 0x28) & 8) || rd64(comp + 0x78) || !code(place))
        return "initialisation did not finish, or physics appeared";

    uint64_t cust = pose_sync_request_appearance(e, le);
    r->entity = e, r->context = ctx, r->local = le, r->place = (void (*)(uint64_t, const float *))place;
    r->bones_ok = 0, r->applied = 0, r->seen_us = sceKernelGetProcessTime();
    __atomic_store_n(&r->comp, comp, __ATOMIC_RELEASE);
    rs_log("OrbiSkate: [+%lu ms] remote skater: shown, entity %p component %p customization %p at %.2f %.2f %.2f", elapsed_ms(), (void *)e,
           (void *)comp, (void *)cust, root[12], root[13], root[14]);
    return NULL;
}

// Destroys only an entity still ours and alive in the same context (ReSkate remove_remote + destroy_reaches_code); else forgets it.
const char *pose_sync_destroy_entity(uint64_t e, uint64_t vtable, uint64_t context) {
    uint64_t owner = rd64(e + 0x40), mgr = rd64(owner + 8), fn = rd64(rd64(mgr) + 0x20);
    int alive = rd64(e) == vtable && rd64(e + 0x20) == context && !(rd8(e + 0x29) & 4) &&
                (vtable != g_base + ADDR_MP_SKATER_ENTITY_VTABLE || !rd64(e + 0xf8)); // +0xf8: a skater's player
    // rs_bus_destroy_entity forwards a bus's root entity ([mgr+0x28]) to the parent bus [mgr+0x20]: that one must be sound too
    uint64_t up = rd64(mgr + 0x28) == e ? rd64(mgr + 0x20) : 0;
    int sound = code(fn) && (rd64(mgr + 0x28) != e || (up && !(up & 7) && code(rd64(rd64(up) + 0x20))));
    if (alive && sound)
        ((void (*)(uint64_t, uint64_t, uint64_t))fn)(mgr, e, owner);
    return alive && sound ? "destroyed" : alive ? "forgotten, its bus link is damaged" : "forgotten, already gone";
}

static void despawn(int slot, const char *why) {
    remote *r = &g_remote[slot];
    uint64_t e = r->entity;
    __atomic_store_n(&r->comp, 0, __ATOMIC_RELEASE);
    r->entity = 0, r->state = REMOTE_NONE;
    remote_board_remove(slot, why, 1); // before its skater: the board's bus hangs under the skater's
    if (!e)
        return;
    rs_log("OrbiSkate: [+%lu ms] remote skater: slot %d %s (%s), entity %p", elapsed_ms(), slot,
           pose_sync_destroy_entity(e, g_base + ADDR_MP_SKATER_ENTITY_VTABLE, r->context), why, (void *)e);
}

void pose_sync_apply(uint64_t comp) {
    for (int s = 0; s < RS_POSE_PEERS; s++) {
        remote *r = &g_remote[s];
        if (!comp || __atomic_load_n(&r->comp, __ATOMIC_ACQUIRE) != comp)
            continue;
        // the same address may hold another component once the level is gone: still ours, no physics
        if (rd64(rd64(comp + 0x18)) != r->entity || rd64(comp + 0x78) || comp == g_local)
            return;
        r->seen_us = sceKernelGetProcessTime(); // still animated by the game, so still in the level
        // ponytail: the tick may be decoding into this state on another thread (a torn bone for a frame); no interpolation
        // between the 20 Hz poses either: add a playback buffer (ReSkate playback_buffers) if the motion looks choppy.
        rx_peer *p = &g_rx[s];
        r->place(r->entity, p->root);
        remote_board_apply(s);
        uint64_t buf = pose_sync_buffer(comp);
        if (!buf)
            return; // resources still streaming
        if (!r->bones_ok) {
            unsigned n = bone_count(comp);
            r->bones_ok = n == RS_POSE_BONES ? 1 : -1;
            rs_log("OrbiSkate: [+%lu ms] remote skater: slot %d, %u bones in its pose%s", elapsed_ms(), s, n,
                   r->bones_ok > 0 ? "" : " (refused, nothing written)");
        }
        if (r->bones_ok < 0)
            return;
        for (unsigned i = 0; i < RS_POSE_BONES; i++)
            restore(&p->state[i], (float *)(buf + 0x30ull * i)); // rotation xyzw and position xyz; scale and w lanes untouched
        r->applied++;
        return;
    }
}

static void remote_tick(void) {
    if (!remote_on())
        return;
    uint64_t le = local_entity();
    for (int s = 0; s < RS_POSE_PEERS; s++) {
        remote *r = &g_remote[s];
        rx_peer *p = &g_rx[s];
        if (s == online_slot() || !online_peer_present(s)) {
            if (r->entity || r->state != REMOTE_NONE)
                despawn(s, "left");
            if (p->known || p->has_root)
                memset(p->seen, 0, sizeof(p->seen)), p->known = p->has_root = 0;
            continue;
        }
        // The game animates every skater it keeps, near or far, every frame: a remote no longer animated while the local
        // skater is was removed by the level (a travel, a reload; run of 2026-10-24: frozen at 4062 poses, never shown again).
        // Its memory may be freed: forget it, never destroy it, and make a new one.
        uint64_t now = sceKernelGetProcessTime();
        int gone = r->entity && now - g_local_seen < 500000u && now - r->seen_us > 1500000u;
        if (r->entity && (gone || (le && le != r->local))) {
            if (!gone && rd64(le + 0x20) == r->context)
                despawn(s, "local skater changed");
            else { // another level, or taken by this one
                rs_log("OrbiSkate: [+%lu ms] remote skater: slot %d forgotten (%s), entity %p, last animated %lu ms ago", elapsed_ms(), s,
                       gone ? "no longer animated" : "another level", (void *)r->entity, (unsigned long)((now - r->seen_us) / 1000));
                __atomic_store_n(&r->comp, 0, __ATOMIC_RELEASE), r->entity = 0, r->state = REMOTE_NONE;
                remote_board_remove(s, "level", 0);
            }
        }
        // A failure holds until the local skater changes (a travel or level load makes a new one): then it is tried again.
        if (r->state == REMOTE_FAILED && le != r->local)
            r->state = REMOTE_NONE;
        if (r->entity && le)
            remote_board_tick(s, r->entity, le);
        if (r->entity || r->state == REMOTE_FAILED || !le || p->known < RS_POSE_BONES || !p->has_root)
            continue;
        const char *why = spawn(r, p->root);
        r->state = why ? REMOTE_FAILED : REMOTE_SHOWN;
        if (why) {
            r->local = le;
            snprintf(r->why, sizeof(r->why), "%s", why);
            rs_log("OrbiSkate: [+%lu ms] remote skater: slot %d not shown: %s", elapsed_ms(), s, why);
        }
    }
}

uint64_t pose_sync_local_entity(void) { return local_entity(); }
uint64_t pose_sync_remote_entity(int slot) { return slot >= 0 && slot < RS_POSE_PEERS ? g_remote[slot].entity : 0; }
uint64_t pose_sync_customization(uint64_t entity) { return find_component(entity, 0, rd32(g_base + ADDR_MP_CUSTOMIZATION_TYPE_RANGE)); }

const char *pose_sync_slot_status(int slot) {
    if (slot < 0 || slot >= RS_POSE_PEERS)
        return "";
    if (slot == online_slot())
        return "you";
    if (!online_peer_present(slot))
        return "";
    const remote *r = &g_remote[slot];
    if (!remote_on())
        return "present (mp_remote off)";
    if (r->state == REMOTE_FAILED)
        return r->why;
    if (r->entity)
        return r->applied ? "skater shown, moving" : "skater shown, waiting for its animation";
    return g_rx[slot].known < RS_POSE_BONES ? "present, waiting for a full pose" : "present";
}
#else
static void remote_tick(void) {}
uint64_t pose_sync_local_entity(void) { return 0; }
uint64_t pose_sync_remote_entity(int slot) { (void)slot; return 0; }
uint64_t pose_sync_customization(uint64_t entity) { (void)entity; return 0; }
void pose_sync_apply(uint64_t component) { (void)component; }
void pose_sync_note_creation(uint64_t entity, uint64_t desc, const uint64_t *params) { (void)entity, (void)desc, (void)params; }
const char *pose_sync_slot_status(int slot) { return slot == online_slot() ? "you" : online_peer_present(slot) ? "present" : ""; }
#endif

int pose_sync_peer_position(int slot, float pos[3]) {
    if (slot < 0 || slot >= RS_POSE_PEERS || slot == online_slot() || !online_peer_present(slot) || !g_rx[slot].has_root)
        return 0;
    memcpy(pos, &g_rx[slot].root[12], 3 * sizeof(float));
    return 1;
}

int pose_sync_peer_root(int slot, float m[16]) {
    if (slot < 0 || slot >= RS_POSE_PEERS || slot == online_slot() || !online_peer_present(slot) || !g_rx[slot].has_root)
        return 0;
    memcpy(m, g_rx[slot].root, 64);
    return 1;
}

uint64_t pose_sync_local_core(void) { return g_local ? rd64(g_local + 0x78) : 0; }

int pose_sync_local_root(float m[16]) {
    uint64_t coll = g_local && rd64(g_local + 0x78) ? rd64(g_local + 0x18) : 0, e = rd64(coll);
    if (!coll || !e || rd64(e + 0x70) != coll)
        return 0;
    uint64_t at = coll + 0x10 + (uint64_t)((uint8_t)rd32(coll + 9) + 2u * (uint8_t)rd32(coll + 0xa)) * 0x20;
    if (!readable(at, 64, NULL, NULL))
        return 0;
    memcpy(m, (const void *)at, 64);
    return 1;
}

void pose_sync_tick(void) {
    static uint64_t log_us;
    static uint32_t rx_datagrams, rx_bytes, rx_other, rx_bad;
    uint8_t buf[1500];
    int src;
    if (!sync_on()) { // this loop is the relay socket's only reader: the chat and the reliable layer still need it with the pose sync off
        for (int i = 0, n; i < 64 && (n = online_recv(&src, buf, sizeof(buf))) > 0; i++)
            if (buf[0] == RS_CHAT_MAGIC && chat_enabled())
                chat_receive(src, buf, (size_t)n);
            else if (buf[0] == RS_REL_MAGIC)
                reliable_receive(src, buf, (size_t)n);
        reliable_tick(sceKernelGetProcessTime() / 1000u);
        return;
    }
    for (int i = 0, n; i < 64 && (n = online_recv(&src, buf, sizeof(buf))) > 0; i++) {
        rx_datagrams++, rx_bytes += (uint32_t)n;
        if (buf[0] == RS_CHAT_MAGIC) {
            chat_receive(src, buf, (size_t)n);
            continue;
        }
        if (buf[0] == RS_REL_MAGIC) {
            reliable_receive(src, buf, (size_t)n);
            continue;
        }
        if (buf[0] == RS_BOARD_MAGIC) {
            remote_board_receive(src, buf, (size_t)n);
            continue;
        }
        if (buf[0] == RS_COSMETICS_MAGIC || buf[0] == RS_BOARD_COSMETICS_MAGIC) {
            remote_cosmetics_receive(src, buf, (size_t)n);
            continue;
        }
        if (buf[0] == RS_VOICE_MAGIC) {
            voice_receive(src, buf, (size_t)n);
            continue;
        }
        if (buf[0] == RS_OBJECTS_MAGIC) {
            session_objects_receive(src, buf, (size_t)n);
            continue;
        }
        if (src < 0 || src >= RS_POSE_PEERS || buf[0] != RS_POSE_MAGIC) {
            rx_other++;
            continue;
        }
        rx_peer *p = &g_rx[src];
        int flags, e;
        unsigned seq;
        if ((e = decode_part(buf, (size_t)n, p->state, p->root, &flags, &seq, p->seen, &p->known)) < 0) {
            p->bad++, rx_bad++;
            continue;
        }
        if (flags & 2)
            p->has_root = 1;
        p->datagrams++, p->entries += (uint32_t)e;
        if (p->datagrams > 1 && (int)seq != p->last_seq && (int)seq != (int)((p->last_seq + 1) & 0xffff))
            p->gaps++;
        p->last_seq = (int)seq;
    }
    remote_tick();
    remote_cosmetics_tick();
    uint64_t now = sceKernelGetProcessTime();
    reliable_tick(now / 1000u);
    if (now - log_us < 5000000u)
        return;
    log_us = now;
    if (g_sent_poses || rx_datagrams || g_blocked)
        rs_log("OrbiSkate: [+%lu ms] pose sync: sent %u poses %u datagrams %u B; received %u datagrams %u B (%u bad, %u not ours); local %p, %u blocked",
               elapsed_ms(), g_sent_poses, g_sent_datagrams, g_sent_bytes, rx_datagrams, rx_bytes, rx_bad, rx_other, (void *)g_local, g_blocked);
    for (int s = 0; s < RS_POSE_PEERS; s++)
        if (g_rx[s].datagrams)
            rs_log("OrbiSkate: pose sync:   slot %d: %u datagrams, %u entries, %u seq gaps, %u bad, %u/%u bones known, root %.2f %.2f %.2f; %s", s,
                   g_rx[s].datagrams, g_rx[s].entries, g_rx[s].gaps, g_rx[s].bad, g_rx[s].known, RS_POSE_BONES, g_rx[s].root[12],
                   g_rx[s].root[13], g_rx[s].root[14], pose_sync_slot_status(s));
#if defined(ADDR_MP_ENTITY_INIT_DATA_VTABLE)
    for (int s = 0; s < RS_POSE_PEERS; s++)
        if (g_remote[s].entity)
            rs_log("OrbiSkate: remote skater:   slot %d entity %p, %u poses applied", s, (void *)g_remote[s].entity, g_remote[s].applied);
#endif
    rs_log("OrbiSkate: pose sync: capture local %u, other %u, core lost %u, not in session %u, no peer %u, waiting %u; %u bones changed per "
           "delta pose", g_x_local, g_x_other, g_x_nocore, g_x_state, g_x_nopeer, g_x_wait, g_delta_poses ? g_delta_bones / g_delta_poses : 0);
    g_delta_poses = g_delta_bones = 0;
    g_x_local = g_x_other = g_x_nocore = g_x_state = g_x_nopeer = g_x_wait = 0;
    g_blocked = g_sent_poses = g_sent_datagrams = g_sent_bytes = rx_datagrams = rx_bytes = rx_other = rx_bad = 0;
    for (int s = 0; s < RS_POSE_PEERS; s++)
        g_rx[s].datagrams = g_rx[s].entries = g_rx[s].gaps = g_rx[s].bad = 0;
}
#else
void pose_sync_capture(uint64_t component) { (void)component; }
void pose_sync_tick(void) {}
uint64_t pose_sync_buffer(uint64_t component) { (void)component; return 0; }
uint64_t pose_sync_holder_buffer(uint64_t holder, unsigned bones) { (void)holder, (void)bones; return 0; }
void pose_sync_apply(uint64_t component) { (void)component; }
void pose_sync_note_creation(uint64_t entity, uint64_t desc, const uint64_t *params) { (void)entity, (void)desc, (void)params; }
const char *pose_sync_slot_status(int slot) { return slot == online_slot() ? "you" : online_peer_present(slot) ? "present" : ""; }
uint64_t pose_sync_local_entity(void) { return 0; }
uint64_t pose_sync_remote_entity(int slot) { (void)slot; return 0; }
uint64_t pose_sync_customization(uint64_t entity) { (void)entity; return 0; }
int pose_sync_peer_position(int slot, float pos[3]) { (void)slot, (void)pos; return 0; }
int pose_sync_peer_root(int slot, float m[16]) { (void)slot, (void)m; return 0; }
int pose_sync_local_root(float m[16]) { (void)m; return 0; }
uint64_t pose_sync_local_core(void) { return 0; }
#endif
