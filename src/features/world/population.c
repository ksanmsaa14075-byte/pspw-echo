// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// population=1: ReSkate Extension/World/local_population_controls (population_enable). The population manager's traffic
// (+0x150) and pedestrian (+0x151) switches start at 0 (rs_population_system_create zeroes +0x14f..+0x152) and only two
// script natives (Enabled, Realm) set them. Offline the graph that calls them does not run in 1.29: San Van has no cars
// and no pedestrians. Once in a level the switches are read for RS_POPULATION_WAIT_MS (what the game set by itself), then
// turned on in both realms, as ReSkate does at its default choice. Game thread (client tick). notes/re/world_population.md

#if defined(ADDR_POPULATION_MANAGERS)
#define RS_POPULATION_WAIT_MS 5000ul

void update_population(void) {
    static int checked, ok, logged[2];
    static unsigned long ready_ms;
    if (!cfg_enabled("population"))
        return;
    if (!checked) {
        checked = 1;
        ok = checked_function("population_enable_traffic") && checked_function("population_enable_pedestrians");
        if (!ok)
            rs_log("OrbiSkate: population: natives MISMATCH, nothing written");
    }
    if (!ok || !g_world_ready) {
        ready_ms = 0;
        return;
    }
    if (!ready_ms)
        ready_ms = elapsed_ms() | 1;
    int wait = elapsed_ms() - ready_ms < RS_POPULATION_WAIT_MS;
    for (uint32_t realm = 0; realm < 2; realm++) {
        uint64_t m = stall_u64(g_base + ADDR_POPULATION_MANAGERS + 8 * realm);
        if (!m || stall_u64(m) != g_base + ADDR_POPULATION_MANAGER_VTABLE || stall_u32(m + ADDR_POPULATION_REALM) != realm)
            continue;
        uint8_t traffic = stall_u8(m + ADDR_POPULATION_TRAFFIC), peds = stall_u8(m + ADDR_POPULATION_TRAFFIC + 1);
        if (!logged[realm]) {
            logged[realm] = 1;
            rs_log("OrbiSkate: [+%lu ms] population: realm %u manager 0x%lx traffic %u pedestrians %u running %u", elapsed_ms(), realm,
                   (unsigned long)m, traffic, peds, (unsigned)stall_u8(m + ADDR_POPULATION_TRAFFIC + 2));
        }
        if (wait || (traffic == 1 && peds == 1))
            continue;
        *(volatile uint8_t *)(m + ADDR_POPULATION_TRAFFIC) = 1;
        *(volatile uint8_t *)(m + ADDR_POPULATION_TRAFFIC + 1) = 1;
        static unsigned writes;
        if (writes++ < 8) // the game turning them off again shows here
            rs_log("OrbiSkate: [+%lu ms] population: realm %u traffic %u -> 1, pedestrians %u -> 1", elapsed_ms(), realm, traffic, peds);
    }
}
#else
void update_population(void) {}
#endif
