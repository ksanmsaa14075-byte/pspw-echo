// SPDX-License-Identifier: GPL-3.0-or-later
//
// key_smooth=1: ReSkate Extension/ReplayKeyframes (replay_keyframes.cpp, replay_curve.cpp). The free camera's framing
// segments are cubic Hermite curves whose tangents the game picks at each key; smoothness σ blends them with those of the
// natural cubic spline through every key, so the camera no longer changes speed at each key. On PS4 the per-segment build
// is inlined in the session rebuild, so the rebuild is hooked (who, on which thread) and the two component slots it sends
// its package through: there the Behaviour 1 segments are rewritten (p0 = p2 - 2 m1, p3 = p1 + 2 m2, k = 0) before the
// game takes them. Called by the game on its own thread, which waits for the send (game functions allowed: slot_build,
// slot_unwrap, as ReSkate). notes/re/replay_keyframes.md
//
// ponytail: no rebuild after a setting change (ReSkate rebuilds at once): it applies at the next key edit.

#include "core/common.h"
#include "features/replay/key_smooth.h"

#include <math.h>

#if defined(ADDR_KEY_SMOOTH_VTABLE)
enum { kMostKeys = 4096, kSlotFloats = ADDR_KEY_SMOOTH_SLOT_SIZE / 4, kCount = 12, SMOOTHED = 0, STOCK, MISMATCH };
#define TINY_GAP (1.0 / 65536.0)

typedef uint64_t (*rebuild_fn)(uint64_t manager, int32_t session);
typedef uint64_t (*send_fn)(uint64_t component, uint64_t out, uint64_t package, uint64_t flag);
typedef uint64_t (*send_handle_fn)(uint64_t component, uint64_t handle, uint64_t package);
typedef void (*slot_build_fn)(uint64_t value, int32_t behaviour, int32_t subject, float *out);
typedef void (*slot_unwrap_fn)(float *adjust, const float *reference, int32_t behaviour);

static const struct { uint8_t index, k; } k_lanes[] = {ADDR_KEY_SMOOTH_FREE_CAMERA_LANES};

static Detour g_rebuild_detour;
static volatile int g_rebuild_hooked, g_hooked;
static send_fn g_send;
static send_handle_fn g_send_handle;
static slot_build_fn g_slot_build;
static slot_unwrap_fn g_slot_unwrap;
// The rebuild under way: its thread (0 none), manager and session. Only that thread's sends are touched.
static volatile uint64_t g_thread, g_manager;
static volatile int32_t g_session;
static int g_sent; // the rebuild sends once (0x20f6470): never smooth a package twice
static volatile unsigned g_smoothed, g_stock, g_mismatch;

static float rd_f(const uint8_t *p) { float v; memcpy(&v, p, 4); return v; }
static void wr_f(uint8_t *p, float v) { memcpy(p, &v, 4); }
static double rd_d(const uint8_t *p) { double v; memcpy(&v, p, 8); return v; }
static int same(float a, float b) { return fabsf(a - b) <= 1e-4f * (1.0f + fabsf(a)); }

// ReSkate c2_velocities: velocities of the natural cubic spline through (t[i], v[i]) (Thomas algorithm). 0 when the
// times don't rise.
static int c2_velocities(const double *t, const double *v, double *vel, double *work, size_t n) {
    for (size_t i = 0; i + 1 < n; i++)
        if (!(t[i + 1] - t[i] > 1e-9))
            return 0;
    if (n == 1) {
        vel[0] = 0;
        return 1;
    }
    for (size_t i = 0; i < n; i++) {
        double a = 0, b = 2, c = 0, r;
        if (i == 0)
            c = 1, r = 3 * (v[1] - v[0]) / (t[1] - t[0]);
        else if (i == n - 1)
            a = 1, r = 3 * (v[i] - v[i - 1]) / (t[i] - t[i - 1]);
        else {
            const double before = t[i] - t[i - 1], after = t[i + 1] - t[i];
            a = after, b = 2 * (before + after), c = before;
            r = 3 * (after * (v[i] - v[i - 1]) / before + before * (v[i + 1] - v[i]) / after);
        }
        const double pivot = i ? b - a * work[i - 1] : b;
        work[i] = c / pivot;
        vel[i] = (r - (i ? a * vel[i - 1] : 0.0)) / pivot;
    }
    for (size_t i = n - 1; i-- > 0;)
        vel[i] -= work[i] * vel[i + 1];
    return 1;
}

static float blend(float stock, double c2, float s) {
    if (!(s > 0))
        return stock;
    return s >= 1 ? (float)c2 : (float)((1.0 - s) * stock + s * c2);
}

// ReSkate smooth_segment, free camera lanes. slots: every key, unwrapped in sequence from `from`.
static int smooth_segment(uint8_t *seg, const double *times, const float *slots, size_t n, size_t from, float s,
                          double *lane, double *vel, double *work) {
    if (from + 1 >= n)
        return STOCK;
    const double gap = times[from + 1] - times[from];
    if (!(gap > TINY_GAP))
        return STOCK;
    if (rd_d(seg + ADDR_KEY_SMOOTH_SEGMENT_FROM + ADDR_KEY_SMOOTH_SLOT_TIME) != times[from] ||
        rd_d(seg + ADDR_KEY_SMOOTH_SEGMENT_TO + ADDR_KEY_SMOOTH_SLOT_TIME) != times[from + 1])
        return MISMATCH;
    struct { size_t index, k; float previous, next; } changes[sizeof(k_lanes) / sizeof(k_lanes[0])];
    size_t count = 0;
    for (size_t l = 0; l < sizeof(k_lanes) / sizeof(k_lanes[0]); l++) {
        const size_t index = k_lanes[l].index, k = k_lanes[l].k, at = index * 4;
        const float p0 = rd_f(seg + ADDR_KEY_SMOOTH_SEGMENT_PREVIOUS + at), p1 = rd_f(seg + ADDR_KEY_SMOOTH_SEGMENT_FROM + at);
        const float p2 = rd_f(seg + ADDR_KEY_SMOOTH_SEGMENT_TO + at), p3 = rd_f(seg + ADDR_KEY_SMOOTH_SEGMENT_NEXT + at);
        const float k1 = rd_f(seg + ADDR_KEY_SMOOTH_SEGMENT_K_FROM + k * 4), k2 = rd_f(seg + ADDR_KEY_SMOOTH_SEGMENT_K_TO + k * 4);
        if (!same(p1, slots[from * kSlotFloats + index]) || !same(p2, slots[(from + 1) * kSlotFloats + index]))
            return MISMATCH;
        for (size_t key = 0; key < n; key++) {
            const float v = slots[key * kSlotFloats + index];
            if (!isfinite(v))
                return STOCK;
            lane[key] = v;
        }
        if (!c2_velocities(times, lane, vel, work, n))
            return STOCK;
        const float m1 = blend((1.0f - k1) * 0.5f * (p2 - p0), vel[from] * gap, s);
        const float m2 = blend((1.0f - k2) * 0.5f * (p3 - p1), vel[from + 1] * gap, s);
        const float previous = p2 - 2.0f * m1, next = p1 + 2.0f * m2;
        if (!isfinite(previous) || !isfinite(next))
            return STOCK;
        changes[count].index = index, changes[count].k = k, changes[count].previous = previous, changes[count].next = next;
        count++;
    }
    for (size_t i = 0; i < count; i++) {
        wr_f(seg + ADDR_KEY_SMOOTH_SEGMENT_PREVIOUS + changes[i].index * 4, changes[i].previous);
        wr_f(seg + ADDR_KEY_SMOOTH_SEGMENT_NEXT + changes[i].index * 4, changes[i].next);
        wr_f(seg + ADDR_KEY_SMOOTH_SEGMENT_K_FROM + changes[i].k * 4, 0.0f);
        wr_f(seg + ADDR_KEY_SMOOTH_SEGMENT_K_TO + changes[i].k * 4, 0.0f);
    }
    return SMOOTHED;
}

// The next node of an EASTL map (ReSkate successor): [0] right, [1] left, [2] parent; after the last, the anchor.
static uint64_t successor(uint64_t node) {
    uint64_t next = *(const uint64_t *)node;
    if (!next) {
        next = *(const uint64_t *)(node + 16);
        if (node == *(const uint64_t *)next) {
            uint64_t climbed;
            do {
                climbed = next;
                next = *(const uint64_t *)(climbed + 16);
            } while (climbed == *(const uint64_t *)next);
            if (*(const uint64_t *)climbed == next)
                next = climbed;
            return next;
        }
        if (!next)
            next = node;
    } else
        while (*(const uint64_t *)(next + 8))
            next = *(const uint64_t *)(next + 8);
    return next;
}

static uint64_t find_session(uint64_t manager, int32_t id) {
    uint64_t node = 0;
    if (!read_u64(manager + ADDR_KEY_SMOOTH_MANAGER_SESSIONS + 0x10, &node))
        return 0;
    for (int depth = 0; node && depth < 64; depth++) {
        if (!readable(node + ADDR_KEY_SMOOTH_SESSION_ID, 4, NULL, NULL))
            return 0;
        const int32_t key = *(const int32_t *)(node + ADDR_KEY_SMOOTH_SESSION_ID);
        if (key == id)
            return node;
        if (!read_u64(node + (id < key ? 8 : 0), &node))
            return 0;
    }
    return 0;
}

static void count_result(int r) {
    __sync_add_and_fetch(r == SMOOTHED ? &g_smoothed : r == MISMATCH ? &g_mismatch : &g_stock, 1);
}

// The package the rebuild sends: its Behaviour 1 segments, smoothed in place.
static void smooth_package(uint64_t package) {
    if (!g_thread || g_thread != (uint64_t)scePthreadSelf() || g_sent || !cfg_enabled("key_smooth"))
        return;
    g_sent = 1;
    float s = cfg_value("key_smooth_amount", 1.0f);
    s = isfinite(s) ? (s < 0 ? 0 : s > 1 ? 1 : s) : 1.0f;
    uint64_t segs = 0, session = find_session(g_manager, g_session);
    if (!(s > 0) || !session || !read_u64(package + ADDR_KEY_SMOOTH_PACKAGE_SEGMENTS, &segs) || !segs ||
        !readable(segs - 8, 8, NULL, NULL))
        return;
    const uint32_t nseg = *(const uint32_t *)(segs - 4) & 0x7fffffff;
    if (!nseg || nseg > kMostKeys || !readable(segs, (size_t)nseg * ADDR_KEY_SMOOTH_SEGMENT_STRIDE, NULL, NULL))
        return;

    // The session's framing keys, in time order.
    const uint64_t anchor = session + ADDR_KEY_SMOOTH_SESSION_KEYS;
    static uint64_t nodes[kMostKeys];
    size_t n = 0;
    for (uint64_t node = *(const uint64_t *)(anchor + 8); node != anchor; node = successor(node)) {
        if (!node || n == kMostKeys)
            return;
        nodes[n++] = node;
    }
    if (n < 2)
        return;
    const size_t slot_bytes = n * ADDR_KEY_SMOOTH_SLOT_SIZE;
    uint8_t *mem = malloc(2 * slot_bytes + 4 * n * sizeof(double) + 16);
    if (!mem)
        return;
    float *built = (float *)(((uintptr_t)mem + 15) & ~(uintptr_t)15), *slots = (float *)((uint8_t *)built + slot_bytes);
    double *times = (double *)((uint8_t *)slots + slot_bytes), *lane = times + n, *vel = lane + n, *work = vel + n;
    int32_t built_subject = 0;
    int have = 0;

    for (uint32_t i = 0; i < nseg; i++) {
        uint8_t *seg = (uint8_t *)(segs + (uint64_t)i * ADDR_KEY_SMOOTH_SEGMENT_STRIDE);
        if (*(const int32_t *)(seg + ADDR_KEY_SMOOTH_SEGMENT_BEHAVIOUR) != ADDR_KEY_SMOOTH_FREE_CAMERA)
            continue;
        const int32_t subject = *(const int32_t *)(seg + ADDR_KEY_SMOOTH_SEGMENT_SUBJECT);
        if (!have || subject != built_subject) { // every key as a slot, under this segment's Behaviour and Subject
            memset(built, 0, slot_bytes);
            for (size_t k = 0; k < n; k++)
                g_slot_build(nodes[k] + ADDR_KEY_SMOOTH_KEY_VALUE, ADDR_KEY_SMOOTH_FREE_CAMERA, subject, built + k * kSlotFloats);
            have = 1, built_subject = subject;
        }
        // Its from key, by time (slot_build copies the key's time into the slot, as into the segment's from slot).
        const double t = rd_d(seg + ADDR_KEY_SMOOTH_SEGMENT_FROM + ADDR_KEY_SMOOTH_SLOT_TIME);
        size_t from = 0;
        while (from < n && rd_d((const uint8_t *)(built + from * kSlotFloats) + ADDR_KEY_SMOOTH_SLOT_TIME) != t)
            from++;
        if (from == n) {
            count_result(MISMATCH);
            continue;
        }
        memcpy(slots, built, slot_bytes);
        for (size_t k = from + 1; k < n; k++)
            g_slot_unwrap(slots + k * kSlotFloats, slots + (k - 1) * kSlotFloats, ADDR_KEY_SMOOTH_FREE_CAMERA);
        for (size_t k = from; k-- > 0;)
            g_slot_unwrap(slots + k * kSlotFloats, slots + (k + 1) * kSlotFloats, ADDR_KEY_SMOOTH_FREE_CAMERA);
        for (size_t k = 0; k < n; k++)
            times[k] = rd_d((const uint8_t *)(slots + k * kSlotFloats) + ADDR_KEY_SMOOTH_SLOT_TIME);
        count_result(smooth_segment(seg, times, slots, n, from, s, lane, vel, work));
    }
    free(mem);
}

static uint64_t rebuild_hook(uint64_t manager, int32_t session) {
    const uint64_t self = (uint64_t)scePthreadSelf();
    if (!__sync_bool_compare_and_swap(&g_thread, 0, self)) // nested or concurrent: left to the game
        return ((rebuild_fn)g_rebuild_detour.StubPtr)(manager, session);
    g_manager = manager, g_session = session, g_sent = 0;
    uint64_t r = ((rebuild_fn)g_rebuild_detour.StubPtr)(manager, session);
    g_thread = 0;
    return r;
}
static uint64_t send_hook(uint64_t component, uint64_t out, uint64_t package, uint64_t flag) {
    smooth_package(package);
    return g_send(component, out, package, flag);
}
static uint64_t send_handle_hook(uint64_t component, uint64_t handle, uint64_t package) {
    smooth_package(package);
    return g_send_handle(component, handle, package);
}

// Points the RELRO slot at `hook` if it holds `site`'s function (bytes checked first), as fog.c.
static int swap_slot(const char *name, uintptr_t slot, const char *site, void *hook, uint64_t *orig) {
    uint64_t fn = checked_function(site), want = (uint64_t)hook;
    if (!fn)
        return 0;
    *orig = fn;
    apply_patch(name, NULL, slot, (const uint8_t *)&fn, 8, slot, (const uint8_t *)&want, 8);
    return *(const volatile uint64_t *)slot == want;
}

void hook_key_smooth(void) {
    g_slot_build = (slot_build_fn)checked_function("key_smooth_slot_build");
    g_slot_unwrap = (slot_unwrap_fn)checked_function("key_smooth_slot_unwrap");
    if (!cfg_enabled("key_smooth"))
        return (void)rs_log("OrbiSkate: key_smooth disabled (key_smooth=0)");
    if (!g_slot_build || !g_slot_unwrap)
        return (void)rs_log("OrbiSkate: key_smooth: slot_build / slot_unwrap MISMATCH, nothing hooked");
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0x328  (20 bytes, no RIP use)
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x28, 0x03, 0x00, 0x00};
    install_logging_hook("key_smooth", "key_smooth_rebuild", &g_rebuild_detour, (void *)rebuild_hook, displaced,
                         sizeof(displaced), &g_rebuild_hooked);
    if (!g_rebuild_hooked)
        return;
    const uintptr_t vt = g_base + ADDR_KEY_SMOOTH_VTABLE;
    if (!swap_slot("key_smooth send slot", vt + ADDR_KEY_SMOOTH_SLOT_SEND, "key_smooth_send", (void *)send_hook,
                   (uint64_t *)&g_send) ||
        !swap_slot("key_smooth send_handle slot", vt + ADDR_KEY_SMOOTH_SLOT_SEND_HANDLE, "key_smooth_send_handle",
                   (void *)send_handle_hook, (uint64_t *)&g_send_handle)) {
        rs_log("OrbiSkate: key_smooth: slot swap failed, no smoothing (the rebuild hook stays, pass-through)");
        return;
    }
    g_hooked = 1;
    rs_log("OrbiSkate: key_smooth: hooked, free camera keys smoothed at their next rebuild");
}

int rs_key_smooth_hooked(void) { return g_hooked; }
void rs_key_smooth_counts(unsigned *smoothed, unsigned *stock, unsigned *mismatch) {
    *smoothed = g_smoothed, *stock = g_stock, *mismatch = g_mismatch;
}
#else
void hook_key_smooth(void) {}
int rs_key_smooth_hooked(void) { return 0; }
void rs_key_smooth_counts(unsigned *smoothed, unsigned *stock, unsigned *mismatch) { *smoothed = *stock = *mismatch = 0; }
#endif
