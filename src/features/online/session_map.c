// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// mp_host_map=1, ReSkate Extension/Multiplayer/Session (observe_local_world, world_state, prepare_join_map): the host's
// map is the session's. Here the host publishes the travel destination its level is (POST /v1/sessions/{id}/map), the
// backend tells the guests (relay EVENT 5) and returns it in GET /v1/sessions/{id}; a guest that is on another map travels
// there with the local travel (travel.c), and its own travels (ferry, MAP > TRAVEL) are refused.

#define RS_MAP_PUBLISH_US (5u * 1000000u)  // host: at most one publish per 5 s until the server has it
#define RS_MAP_FOLLOW_US (15u * 1000000u)  // guest: at most one travel per 15 s (a load leaves the world meanwhile)
#define RS_MAP_REFRESH_US (10u * 1000000u) // guest: re-read the session in case the relay event was lost

static int destination_index(const char *id) {
    for (int i = 0; id[0] && i < travel_destination_count(); i++)
        if (strcmp(id, travel_destination_id(i)) == 0)
            return i;
    return -1;
}

int session_map_guest(void) { return cfg_enabled("mp_host_map") && online_is_host() == 0; }

static void notify(const char *message) {
    static OrbisNotificationRequest req; // 3 KiB: not on the stack
    memset(&req, 0, sizeof(req));
    req.type = NotificationRequest;
    req.targetId = -1;
    snprintf(req.message, sizeof(req.message), "OrbiSkate\n%s", message);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

int session_map_allows_travel(int index) {
    OnlineSession s;
    if (!online_current(&s))
        return 1;
    // A custom map is not playable on the PS4 yet (its load crashes): never in a session, the host's travel included.
    const int custom = index >= travel_custom_first();
    if (!custom && (!session_map_guest() || index == destination_index(s.destination)))
        return 1;
    static uint64_t s_told;
    uint64_t now = sceKernelGetProcessTime();
    if (now - s_told >= 3000000u) { // a ferry graph can ask several times in a row
        s_told = now;
        rs_log("OrbiSkate: [+%lu ms] session_map: travel to '%s' refused, %s (host on '%s')", elapsed_ms(),
               travel_destination_id(index), custom ? "a custom map in a session" : "guest of a session",
               s.destination[0] ? s.destination : "?");
        notify(custom ? "Custom maps are not available online.\nLeave the session to play them."
                      : "In a session, only the host changes maps.\nYou follow the host.");
    }
    return 0;
}

static volatile int s_here = -1;
int session_map_here(void) { return s_here; }

void session_map_tick(uint64_t client) {
    static uint64_t s_tried, s_refreshed;
    if (!g_world_ready)
        return;
    char lm[160];
    read_cstr(*(const volatile uint64_t *)(client + ADDR_CLIENT_DESCRIPTION + 0x20), lm, sizeof(lm));
    int here = s_here = travel_level_index(lm);
    OnlineSession s;
    int role = online_is_host();
    if (!cfg_enabled("mp_host_map") || role < 0 || !online_current(&s))
        return;
    uint64_t now = sceKernelGetProcessTime();
    if (role == 1) {
        if (here >= 0 && strcmp(s.destination, travel_destination_id(here)) != 0 && now - s_tried >= RS_MAP_PUBLISH_US) {
            s_tried = now;
            rs_log("OrbiSkate: [+%lu ms] session_map: host on '%s' (%s), publishing (server had '%s')", elapsed_ms(),
                   travel_destination_id(here), lm, s.destination);
            online_request_map(travel_destination_id(here), travel_destination_name(here));
        }
        return;
    }
    if (now - s_refreshed >= RS_MAP_REFRESH_US) {
        s_refreshed = now;
        online_request_members();
    }
    int host = destination_index(s.destination);
    if (host < 0 || host == here || now - s_tried < RS_MAP_FOLLOW_US)
        return;
    if (session_mods_holding()) { // the host's mods first: their merge reloads the level, the host's map then loads once
        static uint64_t s_said;
        if (now - s_said >= 5000000u)
            s_said = now, rs_log("OrbiSkate: session_map: travel to '%s' waits for the host's mods", s.destination);
        return;
    }
    s_tried = now;
    int queued = travel_queue_destination(host);
    rs_log("OrbiSkate: [+%lu ms] session_map: guest on '%s', host on '%s': travel %s", elapsed_ms(), lm, s.destination,
           queued ? "queued" : "NOT queued (local_travel off or a travel pending)");
}
