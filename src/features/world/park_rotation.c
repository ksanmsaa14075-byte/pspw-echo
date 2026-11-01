// SPDX-License-Identifier: GPL-3.0-or-later
//
// Rotating parks, "Randomize on launch": ReSkate Extension/World/local_park_rotation.cpp (park_owner_ready,
// update_park_rotation) with Engine/Game/World/park_rotation.h and park_randomization.h. notes/re/world_park_rotation.md
//
// Once per boot, as soon as the park manager has its content, each of the three San Vansterdam lots gets a random
// layout: the lot is cleared (empty park name), then one second later the layout is sent ("<family><n>", the name the
// service event matches). Every layout has the same weight; empty lots are not drawn.
// PS4 simplifications: only the launch randomization (no per-lot choice in the menu), sent from the client tick instead
// of the park manager's tick (both on the game thread), never as a session guest (the host's parks win).
// Untested on console.

#include "core/common.h"
#include "features/online/session_map.h"
#include "features/world/park_rotation.h"

#if defined(ADDR_PARK_MANAGER)

typedef struct {
    char text[15];
    int8_t spare; // eastl SSO: 15 - length, >= 0 so the text is inline
} ParkString;

typedef void (*notify_fn)(uint64_t reference, const ParkString *zone, const ParkString *park);

static const struct {
    const char *key;
    unsigned counts[4]; // flump, mega, skate, street (PC 0.32.2 counts, notes/re/world_park_rotation.md)
} k_lots[3] = {{"construction", {8, 4, 4, 9}}, {"historic", {10, 5, 7, 6}}, {"financial", {8, 4, 7, 6}}};
static const char *const k_families[4] = {"flumppark", "megapark", "skatepark", "streetpark"};

static const char *volatile g_status = "Waiting for the park manager.";

static uint64_t q64(uint64_t a) { return *(const volatile uint64_t *)a; }
static uint8_t u8(uint64_t a) { return *(const volatile uint8_t *)a; }

static void park_string(ParkString *s, const char *text) {
    memset(s, 0, sizeof(*s));
    size_t n = strlen(text);
    memcpy(s->text, text, n);
    s->spare = (int8_t)(15 - n);
}

// ReSkate park_owner_ready: the current manager, its vtable, ready, a reference and a live context. 0 = not now.
static uint64_t park_reference(void) {
    uint64_t manager = q64(g_base + ADDR_PARK_MANAGER);
    if (!manager || !readable(manager, ADDR_PARK_MANAGER_READY + 1, NULL, NULL) || q64(manager) != g_base + ADDR_PARK_MANAGER_VTABLE ||
        u8(manager + ADDR_PARK_MANAGER_READY) != 1)
        return 0;
    uint64_t reference = q64(manager + ADDR_PARK_MANAGER_REFERENCE);
    uint32_t offset = *(const volatile uint32_t *)(g_base + ADDR_PARK_CONTEXT_OFFSET);
    if (!reference || offset > 0x1000000u || !readable(reference + offset, ADDR_PARK_CONTEXT_LIVE + 1, NULL, NULL) ||
        u8(reference + offset + ADDR_PARK_CONTEXT_LIVE) != 1)
        return 0;
    return reference;
}

// "<family><variant>" picked among every layout of the lot (ReSkate random_park_choices, park_native_name).
static void random_layout(unsigned lot, char *out, size_t size) {
    static uint32_t seed;
    if (!seed)
        seed = (uint32_t)sceKernelGetProcessTime() | 1u;
    unsigned total = 0;
    for (int f = 0; f < 4; f++)
        total += k_lots[lot].counts[f];
    seed = seed * 1664525u + 1013904223u; // ponytail: LCG, plenty for picking one of ~30 layouts
    unsigned pick = (seed >> 8) % total;
    for (int f = 0; f < 4; f++) {
        if (pick < k_lots[lot].counts[f]) {
            snprintf(out, size, "%s%u", k_families[f], pick + 1);
            return;
        }
        pick -= k_lots[lot].counts[f];
    }
}

void park_rotation_tick(void) {
    static int s_done, s_lot, s_cleared;
    static unsigned long s_next_ms;
    static notify_fn s_notify;
    static char s_layout[16];
    if (s_done || !g_world_ready || !cfg_enabled("park_randomize"))
        return;
    if (session_map_guest()) { // ReSkate ParkLaunchRandomization: joining a host consumes the launch
        s_done = 1, g_status = "In a session: the host's parks.";
        return;
    }
    unsigned long now = elapsed_ms();
    if (now < s_next_ms)
        return;
    s_next_ms = now + 1000; // ReSkate: one clear or load a second
    if (!s_notify) {
        s_notify = (notify_fn)checked_function("park_notify");
        if (!s_notify) {
            s_done = 1, g_status = "Game layout mismatch: park rotation is off.";
            rs_log("OrbiSkate: park_rotation: park_notify bytes MISMATCH, nothing sent");
            return;
        }
    }
    uint64_t reference = park_reference();
    if (!reference) {
        g_status = "Waiting for the park manager.";
        return;
    }
    ParkString zone, park;
    park_string(&zone, k_lots[s_lot].key);
    if (!s_cleared) { // the empty name unloads whatever layout the lot has
        random_layout((unsigned)s_lot, s_layout, sizeof(s_layout));
        park_string(&park, "");
        s_cleared = 1;
    } else {
        park_string(&park, s_layout);
        s_cleared = 0;
        if (++s_lot == 3)
            s_done = 1;
    }
    rs_log("OrbiSkate: [+%lu ms] park_rotation: lot %s %s", now, zone.text, park.text[0] ? park.text : "cleared");
    s_notify(reference, &zone, &park);
    g_status = s_done ? "Random layouts sent." : "Sending random layouts...";
}

const char *rs_park_rotation_status(void) { return cfg_enabled("park_randomize") ? g_status : "Off."; }

#else
void park_rotation_tick(void) {}
const char *rs_park_rotation_status(void) { return "Not on this game version."; }
#endif
