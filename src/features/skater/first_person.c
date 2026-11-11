// SPDX-License-Identifier: GPL-3.0-or-later
// First person camera, port of ReSkate Extension/Skater/client_first_person.cpp and Engine/Game/Skater/first_person_spring.h
// (stabilize, offsets and the spring arm).
// notes/re/skater_first_person.md

#include "core/common.h"
#include "features/skater/first_person.h"
#include "features/overlay/overlay.h"

#include <math.h>

#define FP_DEFAULTS {.board_only = 1, .stabilize = 1, .follow_flips = 1, .smoothing = 60, .head_pitch = 86, .bob = 25, \
    .hide_head = 1, .up = 50, .down = 50, .left = 50, .right = 50, .rotation = {-15, 0, 0}} // 15 degrees down: the board in view
static RsFirstPersonSettings g_set = FP_DEFAULTS;
static volatile int g_on;
static volatile uint32_t g_phys_state;
static char g_status[96] = "off";
static volatile int g_active, g_skater;
static volatile unsigned g_mode;
static float g_game_fov;

void rs_first_person_reset_settings(void) {
    const RsFirstPersonSettings d = FP_DEFAULTS;
    g_set = d;
    rs_first_person_save();
}
RsFirstPersonSettings *rs_first_person_settings(void) { return &g_set; }
void rs_first_person_note_state(uint32_t state) { g_phys_state = state; }
uint32_t rs_first_person_phys_state(void) { return g_phys_state; }

// "Third person on foot" (ReSkate first_person_board_tick): off the board (state 504) for 250 ms hands the camera back, on the board
// again for 120 ms takes it. Game thread.
int rs_first_person_on_foot(void) {
    static int last;
    static uint64_t since;
    uint64_t now = elapsed_ms();
    int foot = g_phys_state == 504;
    if (foot != last)
        last = foot, since = now;
    static int held_foot;
    if (foot && now - since >= 250)
        held_foot = 1;
    else if (!foot && now - since >= 120)
        held_foot = 0;
    return held_foot;
}

// The settings kept in menu.ini: read once on the first tick, written (only what changed) when the menu edits them.
static volatile int g_loaded;
#define FP_SAVED(X)                                                                                                                      \
    X("fp_fov", g_set.fov, 0, 120) X("fp_stabilize", g_set.stabilize, 0, 1) X("fp_board_only", g_set.board_only, 0, 1) X("fp_flips", g_set.follow_flips, 0, 1)                      \
    X("fp_hide_head", g_set.hide_head, 0, 1) X("fp_smoothing", g_set.smoothing, 0, 100) X("fp_head_pitch", g_set.head_pitch, 0, 100)    \
    X("fp_head_roll", g_set.head_roll, 0, 100) X("fp_bob", g_set.bob, 0, 100) X("fp_off_x", g_set.offset[0], -3, 3)                      \
    X("fp_off_y", g_set.offset[1], -3, 3) X("fp_off_z", g_set.offset[2], -3, 3) X("fp_rot_p", g_set.rotation[0], -180, 180)              \
    X("fp_rot_y", g_set.rotation[1], -180, 180) X("fp_rot_r", g_set.rotation[2], -180, 180) X("fp_spring", g_set.spring, 0, 1)            \
    X("fp_spring_up", g_set.up, 0, 100) X("fp_spring_down", g_set.down, 0, 100) X("fp_spring_left", g_set.left, 0, 100)                \
    X("fp_spring_right", g_set.right, 0, 100)

static void load_saved(void) {
#define LOAD(key, field, lo, hi)                                                                                                         \
    {                                                                                                                                    \
        float v = cfg_value(key, (float)(field));                                                                                        \
        if (v >= (lo) && v <= (hi))                                                                                                      \
            field = (__typeof__(field))v;                                                                                                \
    }
    FP_SAVED(LOAD)
#undef LOAD
    g_loaded = 1;
}

void rs_first_person_save(void) {
    if (!g_loaded) // before the first tick read them back: the defaults must not overwrite what was kept
        return;
#define SAVE(key, field, lo, hi) cfg_value_set(key, (float)(field));
    FP_SAVED(SAVE)
#undef SAVE
}
int rs_first_person(void) { return g_on; }
void rs_first_person_set(int on) { g_on = on != 0; }
void rs_first_person_fill_status(RsFirstPersonStatus *out) {
    out->allowed = cfg_enabled("first_person");
    out->active = g_active;
    out->skater = g_skater;
    out->mode = g_mode;
    out->game_fov = g_game_fov;
    memcpy(out->status, g_status, sizeof(out->status));
    out->status[sizeof(out->status) - 1] = 0;
}

#if defined(ADDR_FREE_CAMERA_VTABLE) && defined(ADDR_MP_SKATER_COMPONENT_VTABLE)

static void set_status(const char *s) {
    static unsigned long last_log;
    if (strcmp(s, g_status) != 0) {
        snprintf(g_status, sizeof(g_status), "%s", s);
        if (elapsed_ms() - last_log >= 500) { // a status flapping every frame must not flood the log
            last_log = elapsed_ms();
            rs_log("OrbiSkate: [+%lu ms] first person: %s", last_log, s);
        }
    }
}

// ---- local skater (animation hook) ----
// The 395-joint Animation/Dingo/AnimBase_Default_Skeleton (ReSkate skater_skeleton.h): Head (103) has local +X up, +Y out of
// the face, -Z toward the skater's right. Joint 1 carries the world placement, so composing from the root gives world space.
#define FP_BONES 395
#define FP_HEAD 103
#define FP_FACE 107
#define FP_RIGHT_EYE 108
#define FP_LEFT_EYE 109
#define FP_FORWARD 0.05f // metres ahead of the eyes (keeps the face mesh behind the near plane)
static const uint16_t k_head_chain[] = {0, 1, 7, 42, 43, 44, 45, 101, 102, FP_HEAD};

static volatile uint64_t g_comp;     // local skater component: the one with a physics core
static float g_head_scale[3];        // real head scale, kept while the drawn head is shrunk
static volatile int g_head_scale_ok;

static uint64_t rd64(uint64_t a) {
    uint64_t v = 0;
    return read_u64(a, &v) ? v : 0;
}

void rs_first_person_on_animation(uint64_t comp) {
    if (!g_on || !comp || !cfg_enabled("first_person"))
        return;
    if (comp != g_comp) {
        // ponytail: one readable() per foreign component call while on; cache a "not local" set if it shows in frame time
        if (!rd64(comp + 0x78) || rd64(comp) != g_base + ADDR_MP_SKATER_COMPONENT_VTABLE)
            return;
        if (g_comp && rd64(g_comp + 0x78))
            return; // another component already is the local skater
        g_comp = comp, g_head_scale_ok = 0;
        rs_log("OrbiSkate: [+%lu ms] first person: local skater component %p", elapsed_ms(), (void *)comp);
    }
    g_skater = 1;
    if (!g_set.hide_head || !g_active)
        return;
    uint64_t buf = pose_sync_buffer(comp);
    if (!buf)
        return;
    float *scale = (float *)(buf + 0x30ull * FP_HEAD);
    for (int i = 0; i < 3; i++)
        if (!(scale[i] >= 0.05f && scale[i] <= 20.0f))
            return; // already hidden (or garbage)
    memcpy(g_head_scale, scale, sizeof(g_head_scale));
    g_head_scale_ok = 1;
    scale[0] = scale[1] = scale[2] = 0.001f; // the next evaluation rewrites the pose (ReSkate first_person_hide_head)
}

// ---- head pose -> camera matrix (rows right, up, backward, position) ----
typedef struct {
    float q[4], p[3], s;
} joint;

static void qrot(const float *q, const float *v, float *o) {
    float tx = 2 * (q[1] * v[2] - q[2] * v[1]), ty = 2 * (q[2] * v[0] - q[0] * v[2]), tz = 2 * (q[0] * v[1] - q[1] * v[0]);
    o[0] = v[0] + q[3] * tx + (q[1] * tz - q[2] * ty);
    o[1] = v[1] + q[3] * ty + (q[2] * tx - q[0] * tz);
    o[2] = v[2] + q[3] * tz + (q[0] * ty - q[1] * tx);
}
static void qmul(const float *a, const float *b, float *o) {
    float r[4] = {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
                  a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
    memcpy(o, r, sizeof(r));
}
static void qnorm(float *q) {
    float n = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (!isfinite(n) || n < 0.00001f) {
        q[0] = q[1] = q[2] = 0, q[3] = 1;
        return;
    }
    for (int i = 0; i < 4; i++)
        q[i] /= n;
}

// Appends one parent-local joint {scale, quaternion, translation} to a world transform. 0 if unreadable / not ready.
static int child(const joint *parent, uint64_t buf, unsigned index, joint *out) {
    float b[12];
    memcpy(b, (const void *)(buf + 0x30ull * index), sizeof(b));
    if (index == FP_HEAD && b[0] < 0.05f && b[1] < 0.05f && b[2] < 0.05f && g_head_scale_ok)
        memcpy(b, g_head_scale, sizeof(g_head_scale)); // first person shrank it: compose with the real scale
    static const int used[] = {0, 1, 2, 4, 5, 6, 7, 8, 9, 10};
    for (unsigned i = 0; i < sizeof(used) / sizeof(used[0]); i++)
        if (!isfinite(b[used[i]]) || fabsf(b[used[i]]) >= 1000000.0f)
            return 0;
    const float *q = parent->q;
    float v[3] = {b[8] * parent->s, b[9] * parent->s, b[10] * parent->s}, off[3];
    qrot(q, v, off);
    for (int i = 0; i < 3; i++)
        out->p[i] = parent->p[i] + off[i];
    qmul(q, b + 4, out->q);
    out->s = parent->s * (b[0] + b[1] + b[2]) / 3.0f;
    return 1;
}

static int valid_matrix(const float *m) {
    for (int i = 0; i < 16; i++)
        if (!isfinite(m[i]) || fabsf(m[i]) > 1000000.0f)
            return 0;
    return 1;
}

static const char *head_matrix(uint64_t comp, float *m, float *origin) {
    uint64_t buf = pose_sync_buffer(comp);
    if (!buf)
        return "waiting for the skater pose";
    joint head = {{0, 0, 0, 1}, {0, 0, 0}, 1}, face, eye_r, eye_l;
    for (unsigned i = 0; i < sizeof(k_head_chain) / sizeof(k_head_chain[0]); i++) {
        if (!child(&head, buf, k_head_chain[i], &head))
            return "head pose not ready";
        if (k_head_chain[i] == 1)
            memcpy(origin, head.p, 3 * sizeof(float));
    }
    if (!child(&head, buf, FP_FACE, &face) || !child(&face, buf, FP_RIGHT_EYE, &eye_r) || !child(&face, buf, FP_LEFT_EYE, &eye_l))
        return "head pose not ready";
    float sep = 0;
    for (int i = 0; i < 3; i++)
        sep += (eye_r.p[i] - eye_l.p[i]) * (eye_r.p[i] - eye_l.p[i]);
    sep = sqrtf(sep) / (head.s > 0.01f ? head.s : 0.01f);
    if (!(sep > 0.03f && sep < 0.15f))
        return "head pose failed its shape check (eye distance)";
    static const float vr[3] = {0, 0, -1}, vu[3] = {1, 0, 0}, vf[3] = {0, 1, 0};
    float right[3], up[3], fwd[3];
    qrot(head.q, vr, right), qrot(head.q, vu, up), qrot(head.q, vf, fwd);
    for (int i = 0; i < 3; i++) {
        m[i] = right[i], m[4 + i] = up[i], m[8 + i] = -fwd[i];
        m[12 + i] = (eye_r.p[i] + eye_l.p[i]) * 0.5f + fwd[i] * FP_FORWARD * head.s;
    }
    m[3] = m[7] = m[11] = 0, m[15] = 1;
    return valid_matrix(m) ? NULL : "head camera pose is invalid";
}

// ---- first_person_spring.h: stabilize and target ----
#define FP_PI 3.14159265358979f
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float dot3(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static float wrap_angle(float r) { return remainderf(r, 2 * FP_PI); }

static void orientation(const float *m, float *q) {
    float t = m[0] + m[5] + m[10], s;
    if (t > 0) {
        s = 2 * sqrtf(t + 1);
        q[0] = (m[6] - m[9]) / s, q[1] = (m[8] - m[2]) / s, q[2] = (m[1] - m[4]) / s, q[3] = s / 4;
    } else if (m[0] > m[5] && m[0] > m[10]) {
        s = 2 * sqrtf(1 + m[0] - m[5] - m[10]);
        q[0] = s / 4, q[1] = (m[4] + m[1]) / s, q[2] = (m[8] + m[2]) / s, q[3] = (m[6] - m[9]) / s;
    } else if (m[5] > m[10]) {
        s = 2 * sqrtf(1 + m[5] - m[0] - m[10]);
        q[0] = (m[4] + m[1]) / s, q[1] = s / 4, q[2] = (m[9] + m[6]) / s, q[3] = (m[8] - m[2]) / s;
    } else {
        s = 2 * sqrtf(1 + m[10] - m[0] - m[5]);
        q[0] = (m[8] + m[2]) / s, q[1] = (m[9] + m[6]) / s, q[2] = s / 4, q[3] = (m[1] - m[4]) / s;
    }
    qnorm(q);
}
static void write_rt(float *m, const float *q, const float *pos) {
    static const float ax[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int a = 0; a < 3; a++) {
        float v[3];
        qrot(q, ax[a], v);
        for (int i = 0; i < 3; i++)
            m[a * 4 + i] = v[i];
        m[12 + a] = pos[a];
    }
}
// Rows (right, up, backward) of a level view looking along yaw / pitch, rolled about the view axis. World is Y-up.
static void write_level(float *m, float yaw, float pitch, float roll) {
    float f[3] = {sinf(yaw) * cosf(pitch), sinf(pitch), cosf(yaw) * cosf(pitch)}, r[3] = {-cosf(yaw), 0, sinf(yaw)};
    float u[3] = {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
    float c = cosf(roll), s = sinf(roll);
    for (int i = 0; i < 3; i++) {
        m[i] = r[i] * c + u[i] * s;
        m[4 + i] = u[i] * c - r[i] * s;
        m[8 + i] = -f[i];
    }
}

typedef struct {
    float value, rate;
} euro_t;
static float euro_alpha(float cutoff, float seconds) { return 1 / (1 + 1 / (2 * FP_PI * cutoff) / seconds); }
static void euro(euro_t *e, float change, float seconds, float min_cutoff, float beta) {
    e->rate += (change / seconds - e->rate) * euro_alpha(0.5f, seconds);
    e->value += change * euro_alpha(min_cutoff + beta * fabsf(e->rate), seconds);
}
static struct {
    int ready;
    double time;
    euro_t yaw, pitch, roll, off[3];
} g_st;

static void stabilize(float *res, const float *head, const float *origin, double now) {
    const RsFirstPersonSettings *c = &g_set;
    const float right[3] = {head[0], head[1], head[2]}, up[3] = {head[4], head[5], head[6]};
    const float fwd[3] = {-head[8], -head[9], -head[10]};
    float level = sqrtf(fwd[0] * fwd[0] + fwd[2] * fwd[2]);
    float yaw = level > 0.25f ? atan2f(fwd[0], fwd[2]) : fwd[1] < 0 ? atan2f(up[0], up[2]) : atan2f(-up[0], -up[2]);
    float pitch = asinf(clampf(fwd[1], -1, 1)), lf[16];
    memcpy(lf, head, sizeof(lf));
    write_level(lf, yaw, pitch, 0);
    float roll = atan2f(dot3(right, lf + 4), dot3(right, lf));
    float pt = pitch * c->head_pitch * 0.01f, rt = roll * c->head_roll * 0.01f, off[3];
    for (int i = 0; i < 3; i++)
        off[i] = head[12 + i] - origin[i];
    double el = now - g_st.time;
    int snap = !g_st.ready || !(el >= 0) || el > 0.25;
    for (int i = 0; i < 3 && !snap; i++)
        snap = fabsf(off[i] - g_st.off[i].value) > 3;
    if (snap) {
        g_st.ready = 1, g_st.time = now;
        g_st.yaw = (euro_t){yaw, 0}, g_st.pitch = (euro_t){pt, 0}, g_st.roll = (euro_t){rt, 0};
        for (int i = 0; i < 3; i++)
            g_st.off[i] = (euro_t){off[i], 0};
    } else if (el > 0.00001) {
        g_st.time = now;
        float sec = (float)el, s = c->smoothing * 0.01f;
        float cut = s <= 0 ? 1000.0f : 0.15f * powf(40.0f, 1 - s), beta = 0.6f;
        euro(&g_st.yaw, wrap_angle(yaw - g_st.yaw.value), sec, cut, beta);
        g_st.yaw.value = wrap_angle(g_st.yaw.value);
        euro(&g_st.pitch, pt - g_st.pitch.value, sec, cut, beta);
        euro(&g_st.roll, wrap_angle(rt - g_st.roll.value), sec, cut, beta);
        for (int i = 0; i < 3; i++)
            euro(&g_st.off[i], off[i] - g_st.off[i].value, sec, 0.6f, 1.5f);
    }
    memcpy(res, head, 16 * sizeof(float));
    write_level(res, g_st.yaw.value, g_st.pitch.value, g_st.roll.value);
    float bob = c->bob * 0.01f;
    for (int i = 0; i < 3; i++)
        res[12 + i] = origin[i] + g_st.off[i].value + (off[i] - g_st.off[i].value) * bob;
    // Upside down (up.y below 0.4, fully past -0.1): blend to the real head.
    float flip = c->follow_flips ? clampf((0.4f - up[1]) / 0.5f, 0, 1) : 0;
    if (flip > 0) {
        float qs[4], qr[4], qb[4];
        orientation(res, qs), orientation(head, qr);
        if (qs[0] * qr[0] + qs[1] * qr[1] + qs[2] * qr[2] + qs[3] * qr[3] < 0)
            for (int i = 0; i < 4; i++)
                qr[i] = -qr[i];
        for (int i = 0; i < 4; i++)
            qb[i] = qs[i] + (qr[i] - qs[i]) * flip;
        qnorm(qb);
        float pos[3] = {res[12], res[13], res[14]};
        write_rt(res, qb, pos);
    }
}

// Position offset in the head's frame (right, up, forward), then the rotation offset (pitch, yaw, roll in degrees).
static void target(float *m) {
    const RsFirstPersonSettings *c = &g_set;
    float hq[4], v[3] = {clampf(c->offset[0], -3, 3), clampf(c->offset[1], -3, 3), -clampf(c->offset[2], -3, 3)}, d[3], pos[3];
    orientation(m, hq);
    qrot(hq, v, d);
    for (int i = 0; i < 3; i++)
        pos[i] = m[12 + i] + d[i];
    const float half = FP_PI / 360;
    float p = clampf(c->rotation[0], -180, 180) * half, y = -clampf(c->rotation[1], -180, 180) * half,
          r = -clampf(c->rotation[2], -180, 180) * half;
    float qy[4] = {0, sinf(y), 0, cosf(y)}, qp[4] = {sinf(p), 0, 0, cosf(p)}, qr[4] = {0, 0, sinf(r), cosf(r)}, o[4];
    qmul(qy, qp, o), qmul(o, qr, o), qmul(hq, o, o);
    qnorm(o);
    write_rt(m, o, pos);
}

// ---- first_person_spring.h: Spring, damp, update (spring part) ----
// Position relative to joint 1 and rotation lag behind the target, per axis of the target's frame. The elapsed time is the real
// clock's since the last sample: the render hook and the tick fallback may both sample in one frame (or the render hook twice),
// each only integrates the time since the previous one, so one state is enough (ReSkate's FrameSpring replays a frame because its
// render sample reuses the tick's time).
static struct {
    int ready;
    double time;
    float pos[3], vel[3], avel[3], prev_target[3], prev_origin[3], rot[4];
} g_sp;

static float dist3(const float *a, const float *b) {
    float d[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
    return sqrtf(dot3(d, d));
}
static void rotation_vector(const float *in, float *v) {
    float q[4] = {in[0], in[1], in[2], in[3]};
    qnorm(q);
    if (q[3] < 0)
        for (int i = 0; i < 4; i++)
            q[i] = -q[i];
    float n = sqrtf(dot3(q, q)), f = n < 0.00001f ? 2 : 2 * atan2f(n, q[3]) / n;
    for (int i = 0; i < 3; i++)
        v[i] = q[i] * f;
}
static void from_rotation_vector(const float *v, float *q) {
    float a = sqrtf(dot3(v, v)), f = a < 0.00001f ? 0.5f : sinf(a / 2) / a;
    q[0] = v[0] * f, q[1] = v[1] * f, q[2] = v[2] * f, q[3] = cosf(a / 2);
    qnorm(q);
}
// Strength sets the lag time, not the pull toward the target; the error never grows nor crosses zero.
static void damp(float *error, float *velocity, float strength, float seconds) {
    if (!(strength > 0)) {
        *error = *velocity = 0;
        return;
    }
    float freq = 2 / fmaxf(fminf(strength, 100) * 0.01f, 0.001f), prev = *error, decay = expf(-freq * seconds);
    float change = *velocity + freq * *error;
    *error = (*error + change * seconds) * decay;
    *velocity = (*velocity - freq * change * seconds) * decay;
    if (*error * prev <= 0)
        *error = *velocity = 0;
    else if (fabsf(*error) > fabsf(prev))
        *error = prev, *velocity = 0;
}
static void spring(float *m, const float *origin, double now) {
    const RsFirstPersonSettings *c = &g_set;
    float pos[3] = {m[12] - origin[0], m[13] - origin[1], m[14] - origin[2]}, rot[4];
    orientation(m, rot);
    double el = now - g_sp.time;
    if (!g_sp.ready || !c->spring || !(el >= 0) || el > 0.25 || dist3(pos, g_sp.prev_target) > 5 || dist3(origin, g_sp.prev_origin) > 5) {
        g_sp.ready = 1, g_sp.time = now;
        for (int i = 0; i < 3; i++)
            g_sp.pos[i] = g_sp.prev_target[i] = pos[i], g_sp.prev_origin[i] = origin[i], g_sp.vel[i] = g_sp.avel[i] = 0;
        memcpy(g_sp.rot, rot, sizeof(rot));
        return;
    }
    g_sp.time = now;
    memcpy(g_sp.prev_target, pos, sizeof(pos));
    memcpy(g_sp.prev_origin, origin, sizeof(pos));
    float inv[4] = {-rot[0], -rot[1], -rot[2], rot[3]}, d[3], err[3], vel[3], q[4], aerr[3], avel[3];
    for (int i = 0; i < 3; i++)
        d[i] = g_sp.pos[i] - pos[i];
    qrot(inv, d, err), qrot(inv, g_sp.vel, vel), qrot(inv, g_sp.avel, avel);
    qmul(inv, g_sp.rot, q);
    rotation_vector(q, aerr);
    float avg = (c->up + c->down + c->left + c->right) / 4, sec = (float)el;
    damp(&err[0], &vel[0], err[0] > 0 ? c->left : c->right, sec);
    damp(&err[1], &vel[1], err[1] > 0 ? c->down : c->up, sec);
    damp(&err[2], &vel[2], avg, sec);
    damp(&aerr[0], &avel[0], aerr[0] > 0 ? c->down : c->up, sec);
    damp(&aerr[1], &avel[1], aerr[1] > 0 ? c->right : c->left, sec);
    damp(&aerr[2], &avel[2], avg, sec);
    qrot(rot, err, d);
    for (int i = 0; i < 3; i++)
        g_sp.pos[i] = pos[i] + d[i];
    qrot(rot, vel, g_sp.vel), qrot(rot, avel, g_sp.avel);
    from_rotation_vector(aerr, q);
    qmul(rot, q, g_sp.rot);
    qnorm(g_sp.rot);
    for (int i = 0; i < 3; i++)
        d[i] = origin[i] + g_sp.pos[i];
    write_rt(m, g_sp.rot, d);
}

// ---- camera (client tick) ----
typedef void (*set_mode_fn)(uint64_t controller, uint32_t mode);
typedef void (*set_transform_fn)(uint64_t camera, const float *matrix);
static uint64_t g_ctrl, g_cam; // owned while g_active
static float g_saved_fov;

// The local camera controller ([player manager + 0x710], local id 0) and its FreeCamera, type-checked. 0 if unavailable.
static uint64_t controller(uint64_t client, uint64_t *camera) {
    uint64_t ctx = rd64(client + 8), mgr = 0, ctrl = 0, cam = 0;
    if (ctx && readable(g_base + ADDR_MP_PLAYER_MANAGER_OFFSET, 4, NULL, NULL))
        mgr = rd64(ctx + *(const volatile uint32_t *)(g_base + ADDR_MP_PLAYER_MANAGER_OFFSET));
    if (mgr)
        ctrl = rd64(mgr + ADDR_PLAYER_MANAGER_CAMERA_CONTROLLER);
    if (!ctrl || rd64(ctrl) != g_base + ADDR_CAMERA_CONTROLLER_VTABLE || !readable(ctrl, 0x120, NULL, NULL))
        return 0;
    cam = *(const volatile uint64_t *)(ctrl + ADDR_CAMERA_CONTROLLER_FREE_CAMERA);
    if (!cam || rd64(cam) != g_base + ADDR_FREE_CAMERA_VTABLE || !readable(cam, 0x200, NULL, NULL))
        return 0;
    *camera = cam;
    return ctrl;
}

// Both game functions, reached the way the game does (vtable slots), bytes checked once.
static int functions(set_mode_fn *mode, set_transform_fn *transform) {
    static int state; // 0 unchecked, 1 ok, -1 refused
    static uint64_t m, t;
    if (!state) {
        m = checked_function("camera_mode_switch"), t = checked_function("free_camera_set_transform");
        uint64_t ms = rd64(g_base + ADDR_CAMERA_CONTROLLER_VTABLE + ADDR_CAMERA_MODE_SWITCH_SLOT);
        uint64_t ts = rd64(g_base + ADDR_FREE_CAMERA_VTABLE + ADDR_FREE_CAMERA_SET_TRANSFORM_SLOT);
        state = m && t && ms == m && ts == t ? 1 : -1;
        rs_log("OrbiSkate: first person: set_mode %p (slot %p), set_transform %p (slot %p): %s", (void *)m, (void *)ms, (void *)t,
               (void *)ts, state > 0 ? "ok" : "REFUSED, first person off");
    }
    *mode = (set_mode_fn)m, *transform = (set_transform_fn)t;
    return state > 0;
}

static float cam_fov(uint64_t cam) { return *(const volatile float *)(cam + ADDR_CAMERA_FOV); }
static void put_fov(uint64_t cam, float fov) {
    if (isfinite(fov) && fov > 1.0f && fov < 175.0f)
        *(volatile float *)(cam + ADDR_CAMERA_FOV) = fov;
}

static void release(uint64_t ctrl, set_mode_fn set_mode) {
    if (g_saved_fov > 0)
        put_fov(g_cam, g_saved_fov);
    if (*(const volatile uint32_t *)(ctrl + ADDR_CAMERA_CONTROLLER_MODE) == 1)
        set_mode(ctrl, 0);
    g_active = 0, g_saved_fov = 0, g_st.ready = 0;
    set_status("off, game camera restored");
}

static OrbisPthread g_tick_thread;
static volatile uint64_t g_render_ms; // the render path placed the camera at this time

// Head pose -> stabilized, offset camera, written to the FreeCamera. 0 when the pose is invalid.
static int publish(set_transform_fn set_transform, const float *head, const float *origin) {
    float m[16];
    double now = (double)sceKernelGetProcessTime() / 1000000.0;
    if (g_set.stabilize)
        stabilize(m, head, origin, now);
    else
        memcpy(m, head, sizeof(m)), g_st.ready = 0;
    target(m);
    spring(m, origin, now);
    if (!valid_matrix(m)) {
        set_status("camera pose is invalid");
        return 0;
    }
    set_transform(g_cam, m);
    if (g_set.fov >= 40.0f && g_set.fov <= 120.0f)
        put_fov(g_cam, g_set.fov); // every time: the camera may refresh its FOV from its own settings
    return 1;
}

// Off the board the game writes no camera height, so the R3 cycle (native_settings.c) never runs: R3 alone then toggles first person
// itself, otherwise first person kept from the board could never be left on foot.
static void foot_toggle(void) {
    static uint32_t last;
    uint32_t now = overlay_pad_raw();
    int press = (now & 0x6) == 0x4 && !(last & 0x4); // R3 without L3 (L3+R3 is the menu combo)
    last = now;
    if (press && cfg_enabled("first_person_cycle") && cfg_enabled("first_person") && !overlay_menu_open() && !g_set.board_only &&
        g_world_ready && rs_first_person_on_foot()) {
        g_on = !g_on;
        rs_log("OrbiSkate: [+%lu ms] first person: R3 on foot, %s", elapsed_ms(), g_on ? "on" : "off");
    }
}

void rs_first_person_tick(uint64_t client) {
    if (!g_loaded)
        load_saved();
    foot_toggle();
    int want = g_on && g_world_ready && cfg_enabled("first_person") && !(g_set.board_only && rs_first_person_on_foot());
    if (!want && !g_active)
        return;
    set_mode_fn set_mode;
    set_transform_fn set_transform;
    if (!functions(&set_mode, &set_transform)) {
        g_on = 0, g_active = 0;
        set_status("game functions not recognised, off");
        return;
    }
    uint64_t cam = 0, ctrl = controller(client, &cam);
    if (g_active && (ctrl != g_ctrl || cam != g_cam)) {
        g_active = 0, g_saved_fov = 0, g_st.ready = 0; // a new world owns a new camera: forget the old one, touch nothing
        set_status("camera replaced by the game");
    }
    if (!ctrl) {
        if (want)
            set_status("waiting for the local camera controller");
        return;
    }
    uint32_t mode = *(const volatile uint32_t *)(ctrl + ADDR_CAMERA_CONTROLLER_MODE);
    g_mode = mode;
    if (!want) {
        release(ctrl, set_mode);
        return;
    }
    if (g_active && mode != 1) {
        g_active = 0, g_saved_fov = 0, g_st.ready = 0;
        set_status("another camera mode took the view, paused");
        return;
    }
    float head[16], origin[3];
    const char *why = g_comp ? head_matrix(g_comp, head, origin) : "no local skater seen (needs mp_probe=1)";
    if (why) {
        set_status(why); // keep the last pose
        return;
    }
    if (!g_active) {
        if (mode != 0) {
            char s[96];
            snprintf(s, sizeof(s), "waiting for the gameplay camera (mode %u, want 0)", mode);
            set_status(s);
            return;
        }
        float fov = cam_fov(cam);
        g_game_fov = g_saved_fov = isfinite(fov) && fov > 1.0f && fov < 175.0f ? fov : 0;
        set_mode(ctrl, 1);
        if (*(const volatile uint32_t *)(ctrl + ADDR_CAMERA_CONTROLLER_MODE) != 1) {
            g_on = 0;
            set_status("the FreeCamera did not take the view, off");
            return;
        }
        g_ctrl = ctrl, g_cam = cam, g_active = 1, g_st.ready = 0, g_sp.ready = 0;
        rs_log("OrbiSkate: first person: controller %p camera %p, game FOV %.1f, eyes %.2f %.2f %.2f, joint 1 %.2f %.2f %.2f",
               (void *)ctrl, (void *)cam, g_saved_fov, head[12], head[13], head[14], origin[0], origin[1], origin[2]);
    }
    g_tick_thread = scePthreadSelf();
    // The render path placed the camera from this frame's pose (ReSkate first_person_on_render): the tick only keeps the view.
    if (g_render_ms && elapsed_ms() - g_render_ms < 100) {
        set_status(g_set.stabilize ? "on (true first person, render pose)" : "on (follows the head, render pose)");
        return;
    }
    if (publish(set_transform, head, origin))
        set_status(g_set.stabilize ? "on (true first person)" : "on (follows the head)");
}

// ReSkate first_person_on_render: each frame runs the client tick (camera), then the skater's animation (often on a worker), then
// that pose handed to the renderer (board_render_pose, the same render path for the skater's holder as for a board's). Placing the
// camera there, from the pose about to be drawn, keeps the view on the body with no frame of lag. Only on the tick's thread, as
// ReSkate (the camera is the game thread's): elsewhere the tick keeps doing it.
void rs_first_person_on_render(uint64_t holder) {
    if (!g_active || !g_comp || !holder || holder != rd64(g_comp + 0xa8))
        return;
    const int same = scePthreadSelf() == g_tick_thread;
    static int logged;
    if (!logged) {
        logged = 1;
        rs_log("OrbiSkate: [+%lu ms] first person: the local skater's render pose seen, holder %p, %s", elapsed_ms(), (void *)holder,
               same ? "on the tick's thread: the camera follows the drawn pose" : "on another thread: the tick keeps the camera");
    }
    set_mode_fn set_mode;
    set_transform_fn set_transform;
    float head[16], origin[3];
    if (!same || !functions(&set_mode, &set_transform) || head_matrix(g_comp, head, origin))
        return;
    if (publish(set_transform, head, origin))
        g_render_ms = elapsed_ms();
}

#else
void rs_first_person_on_animation(uint64_t component) { (void)component; }
void rs_first_person_on_render(uint64_t holder) { (void)holder; }
void rs_first_person_tick(uint64_t client) {
    (void)client;
    if (g_on) {
        g_on = 0;
        snprintf(g_status, sizeof(g_status), "no address for this game version");
    }
}
#endif
