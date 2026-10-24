// SPDX-License-Identifier: GPL-3.0-or-later
//
// Nametags, as ReSkate's (nametag_overlay.cpp draw_nametags): the head point is projected with the camera's world matrix (rows right,
// up, back, position) and its vertical FOV. Names come from the backend's member list (GET /v1/sessions/{id}, features/online).
// notes/re/multiplayer_nametags.md

#include "core/common.h"
#include "features/multiplayer/nametags.h"
#include "features/skater/freecam.h"

#include <math.h>

#define RS_TAG_HEAD 1.0f   // metres above the received root, as ReSkate's tag.head (session.cpp: root position + 1 m up)
#define RS_TAG_RANGE 120.0f // ReSkate's name_distance

static NametagFrame g_frame;
static volatile uint32_t g_seq; // odd while the tick writes g_frame

static void publish(const NametagFrame *f) {
    __atomic_add_fetch(&g_seq, 1, __ATOMIC_ACQ_REL);
    g_frame = *f;
    __atomic_add_fetch(&g_seq, 1, __ATOMIC_ACQ_REL);
}

int nametags_frame(NametagFrame *out) {
    for (int tries = 0; tries < 4; tries++) {
        uint32_t s = __atomic_load_n(&g_seq, __ATOMIC_ACQUIRE);
        if (s & 1)
            continue;
        *out = g_frame;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&g_seq, __ATOMIC_ACQUIRE) == s)
            return out->at_us && sceKernelGetProcessTime() - out->at_us < 250000u;
    }
    return 0;
}

// The member list is copied every 30 ticks; a present slot without a row asks the net thread again (every 5 s at most).
static void member_name(int slot, char *out, size_t n) {
    static OnlineMember rows[ONLINE_MEMBERS_MAX];
    static int count;
    static unsigned ticks;
    static uint64_t asked_us;
    if (ticks++ % 30 == 0)
        count = online_members(rows, ONLINE_MEMBERS_MAX);
    for (int i = 0; i < count; i++)
        if (rows[i].slot == slot && rows[i].name[0]) {
            snprintf(out, n, "%s", rows[i].name);
            return;
        }
    snprintf(out, n, "Player %d", slot + 1);
    uint64_t now = sceKernelGetProcessTime();
    if (now - asked_us > 5000000u) {
        asked_us = now;
        online_request_members();
    }
}

void nametags_tick(uint64_t client) {
    static int fov_warned;
    NametagFrame f;
    memset(&f, 0, sizeof(f));
    float head[NAMETAG_SLOTS][3], m[16];
    int any = 0;
    if (cfg_enabled("nametags") && online_state() == ONLINE_IN_SESSION)
        for (int s = 0; s < NAMETAG_SLOTS; s++)
            any |= pose_sync_peer_position(s, head[s]) << s;
    if (!any || !rs_view_pose(client, m)) {
        if (g_frame.at_us)
            publish(&f); // at_us 0: nothing
        return;
    }
    float fov = rs_view_fov(client);
    if (fov <= 0.0f) { // ReSkate draws nothing without a valid FOV (nametags_pending)
        if (!fov_warned++)
            rs_log("OrbiSkate: [+%lu ms] nametags: view FOV unknown, nametags hidden", elapsed_ms());
        if (g_frame.at_us)
            publish(&f);
        return;
    }
    float t = tanf(fov * 3.14159265f / 360.0f);
    for (int s = 0; s < NAMETAG_SLOTS; s++) {
        if (!(any >> s & 1))
            continue;
        float d[3] = {head[s][0] - m[12], head[s][1] + RS_TAG_HEAD - m[13], head[s][2] - m[14]};
        float depth = -(d[0] * m[8] + d[1] * m[9] + d[2] * m[10]);
        float side = d[0] * m[0] + d[1] * m[1] + d[2] * m[2], up = d[0] * m[4] + d[1] * m[5] + d[2] * m[6];
        float dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (depth < 0.5f || dist > RS_TAG_RANGE) // behind the camera, or too far
            continue;
        f.x[s] = side / (depth * t), f.y[s] = up / (depth * t);
        if (fabsf(f.y[s]) > 1.2f || fabsf(f.x[s]) > 2.0f) // off screen (16:9: |x| <= 1.78)
            continue;
        char name[33];
        member_name(s, name, sizeof(name));
        snprintf(f.label[s], sizeof(f.label[s]), "%s\t%d m", name, (int)dist); // name, then the distance (ui.cpp rs_ui_labels)
    }
    f.at_us = sceKernelGetProcessTime();
    publish(&f);
}
