// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// population=1: ReSkate Extension/World/local_population_controls (population_enable). The population manager's traffic
// (+0x150) and pedestrian (+0x151) switches start at 0 (rs_population_system_create zeroes +0x14f..+0x152) and only two
// script natives (Enabled, Realm) set them. Once in a level the switches are read for RS_POPULATION_WAIT_MS (what the
// game set by itself), then turned on in both realms, as ReSkate does at its default choice. Game thread (client tick).
// Run of 2026-10-23: both realms read 0/0 running 1, never written, still no cars nor pedestrians: every change of the
// manager, switches, config (+0x108, TrafficSystemConfig) densities and actor counts is now logged. notes/re/world_population.md

#if defined(ADDR_POPULATION_MANAGERS)
#define RS_POPULATION_WAIT_MS 5000ul
#define RS_POPULATION_LOGS 24

typedef struct {
    uint64_t manager, config;
    uint32_t flags, cars, peds; // flags: traffic | pedestrians << 8 | running << 16
    uint32_t density[5];        // ReSkate population_offsets 0x70 (float), 0x58, 0x54, 0x5c (float), 0x64
} PopulationSeen;

static uint32_t vector_count(uint64_t at) {
    uint64_t begin = stall_u64(at), end = stall_u64(at + 8);
    return end >= begin && end - begin <= 8000 ? (uint32_t)((end - begin) / 8) : ~0u;
}

// Where the server's first actors are (entity layout of notes/re/multiplayer_skater_component.md, as the mp probe reads
// the skater: transform collection +0x70 with back pointer, matrix at +0x10 + (first + 2 * extra) * 0x20, position row 3).
static void log_actor_positions(const char *what, uint64_t vector) {
    uint64_t begin = stall_u64(vector);
    for (uint32_t i = 0; i < 4 && i < vector_count(vector); i++) {
        uint64_t e = stall_u64(begin + 8 * i);
        if (e != ~0ull && (e & 0x4000000000000000ull)) { // entity handle: resolve it through the registry
            uint64_t reg = stall_u64(g_base + ADDR_ENTITY_REGISTRY);
            uint64_t slot = stall_u64(reg + 0x20) + 320 * (e & stall_u32(reg + 0x10));
            e = stall_u64(slot) == e ? stall_u64(slot + 8) : ~0ull;
        }
        uint64_t coll = stall_u64(e + 0x70);
        if (e == ~0ull || coll == ~0ull || stall_u64(coll) != e) {
            rs_log("OrbiSkate: population:   %s %u: 0x%lx, no transform collection", what, i, (unsigned long)e);
            continue;
        }
        uint64_t mtx = coll + 0x10 + (stall_u8(coll + 9) + 2 * stall_u8(coll + 0xa)) * 0x20;
        uint32_t xyz[3] = {(uint32_t)stall_u32(mtx + 0x30), (uint32_t)stall_u32(mtx + 0x34), (uint32_t)stall_u32(mtx + 0x38)};
        float f[3];
        memcpy(f, xyz, sizeof(f));
        rs_log("OrbiSkate: population:   %s %u: entity 0x%lx vtable IDA 0x%lx at %.1f %.1f %.1f", what, i, (unsigned long)e,
               (unsigned long)(stall_u64(e) - g_base + 0x400000), f[0], f[1], f[2]);
    }
}

static void observe(uint32_t realm, uint64_t m, const char *why) {
    static PopulationSeen seen[2];
    static unsigned logs;
    PopulationSeen now = {m, 0, 0, 0, 0, {0}};
    if (m) {
        now.flags = (uint32_t)(stall_u8(m + ADDR_POPULATION_TRAFFIC) | stall_u8(m + ADDR_POPULATION_TRAFFIC + 1) << 8 |
                               stall_u8(m + ADDR_POPULATION_TRAFFIC + 2) << 16);
        now.config = stall_u64(m + 0x108) & ~4ull;
        now.cars = vector_count(m + 0xa8), now.peds = vector_count(m + 0xe8);
        static const uint8_t offsets[5] = {0x70, 0x58, 0x54, 0x5c, 0x64};
        if (now.config && readable(now.config, 0x78, NULL, NULL))
            for (int i = 0; i < 5; i++)
                now.density[i] = (uint32_t)stall_u32(now.config + offsets[i]);
    }
    if (!why && !memcmp(&now, &seen[realm], sizeof(now)))
        return;
    seen[realm] = now;
    if (logs++ >= RS_POPULATION_LOGS)
        return;
    rs_log("OrbiSkate: [+%lu ms] population: realm %u%s manager 0x%lx traffic %u pedestrians %u running %u, cars %u pedestrians %u, "
           "config 0x%lx densities 0x%x 0x%x 0x%x 0x%x 0x%x",
           elapsed_ms(), realm, why ? why : "", (unsigned long)m, now.flags & 0xff, now.flags >> 8 & 0xff, now.flags >> 16,
           now.cars, now.peds, (unsigned long)now.config, now.density[0], now.density[1], now.density[2], now.density[3],
           now.density[4]);
}

// LivingWorldSettings, once per level: realms and authorities (u32 enum, 1 = server realm, the only one that spawns:
// sub_66C86C0 runs in the server context and spawns when VehiclesAuthority == the manager's realm), entity container
// counts and maximums. Offsets from the class's own field records (notes/re/world_population.md).
static void log_living_world(void) {
    static uint64_t cache;
    uint64_t o = settings_object(g_base + ADDR_LIVING_WORLD_SETTINGS_TYPE, &cache);
    if (!o) {
        rs_log("OrbiSkate: population: LivingWorldSettings not found");
        return;
    }
    rs_log("OrbiSkate: [+%lu ms] population: LivingWorldSettings 0x%lx NavSystemBridgeRealm %u AIBuildKitSystemRealm %u "
           "SkatersAuthority %u VehiclesAuthority %u PedestriansAuthority %u, containers client vehicles %u server vehicles %u "
           "server pedestrians %u, MaxVehicles %u MaxPedestrians %u MaxVehiclesSpawnedPerFrame %u",
           elapsed_ms(), (unsigned long)o, (unsigned)stall_u32(o + 0x40), (unsigned)stall_u32(o + 0x4c),
           (unsigned)stall_u32(o + 0x60), (unsigned)stall_u32(o + 0x38), (unsigned)stall_u32(o + 0x68),
           (unsigned)stall_u32(o + 0x50), (unsigned)stall_u32(o + 0x58), (unsigned)stall_u32(o + 0x54),
           (unsigned)stall_u32(o + 0x5c), (unsigned)stall_u32(o + 0x6c), (unsigned)stall_u32(o + 0x48));
}

void update_population(void) {
    static int checked, ok;
    static unsigned long ready_ms;
    // population_probe: the observation alone (logs, census), nothing written; population=1 also turns the switches on.
    const int write = cfg_enabled("population");
    if (!write && !cfg_enabled("population_probe"))
        return;
    if (!checked) {
        checked = 1;
        ok = checked_function("population_enable_traffic") && checked_function("population_enable_pedestrians");
        if (!ok)
            rs_log("OrbiSkate: population: natives MISMATCH, nothing written");
        // population_off_base (console 2026-10-29, notes/re/world_population.md): on a PS4 Slim or Fat the server realm still spawns its
        // 75 cars and 300 pedestrians, which never reach the client, but their sounds (whistles, skateboards) can be heard. The game
        // turns the switches on through the two natives only: their store (`mov [rax+0x150/0x151], cl`, 6 bytes at +0x16) is NOPed,
        // so the switches stay at their initial 0. The PS4 Pro (neo mode) and the PS5 keep the game's own behaviour.
        const int neo = sceKernelIsNeoMode() == 1;
        rs_log("OrbiSkate: population: console %s", neo ? "PS4 Pro / PS5 (neo mode)" : "PS4 Slim / Fat");
        if (ok && !neo && !write) {
            static const uint8_t store_traffic[6] = {0x88, 0x88, 0x50, 0x01, 0x00, 0x00};
            static const uint8_t store_peds[6] = {0x88, 0x88, 0x51, 0x01, 0x00, 0x00};
            static const uint8_t nops6[6] = {0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
            const AddrSite *t = find_site("population_enable_traffic"), *p = find_site("population_enable_pedestrians");
            if (t && p) {
                apply_patch("population_off_base traffic", "population_off_base", g_base + t->offset + 22, store_traffic,
                            sizeof(store_traffic), g_base + t->offset + 22, nops6, sizeof(nops6));
                apply_patch("population_off_base pedestrians", "population_off_base", g_base + p->offset + 22, store_peds,
                            sizeof(store_peds), g_base + p->offset + 22, nops6, sizeof(nops6));
            }
        }
#if defined(ADDR_GHOST_RELEVANCE_SEND)
        // The server sends a ghost to a connection only if the ghost's 320-bit relevance mask has the connection's player
        // bit ([conn+0x660]+0xd9c). The 75 cars and 300 pedestrians never get it offline (none reach the client). Drop the
        // test: every ghost goes to the connection. ponytail: sends the whole city's population, a real fix sets the bit.
        static const uint8_t send_bytes[] = {0x48, 0x0f, 0xa3, 0xc1, 0x73, 0x28}, batch_bytes[] = {0x48, 0x0f, 0xa3, 0xc1, 0x73, 0xa3};
        static const uint8_t nops[] = {0x90, 0x90};
        apply_patch("population_all_ghosts send", "population_all_ghosts", g_base + ADDR_GHOST_RELEVANCE_SEND + 4, send_bytes,
                    sizeof(send_bytes), g_base + ADDR_GHOST_RELEVANCE_SEND, nops, sizeof(nops));
        apply_patch("population_all_ghosts batch", "population_all_ghosts", g_base + ADDR_GHOST_RELEVANCE_BATCH + 4, batch_bytes,
                    sizeof(batch_bytes), g_base + ADDR_GHOST_RELEVANCE_BATCH, nops, sizeof(nops));
#endif
    }
    if (!ok || !g_world_ready) {
        ready_ms = 0;
        return;
    }
    if (!ready_ms) {
        ready_ms = elapsed_ms() | 1;
        log_living_world();
    }
    int wait = elapsed_ms() - ready_ms < RS_POPULATION_WAIT_MS;
    for (uint32_t realm = 0; realm < 2; realm++) {
        uint64_t m = stall_u64(g_base + ADDR_POPULATION_MANAGERS + 8 * realm);
        if (m && (stall_u64(m) != g_base + ADDR_POPULATION_MANAGER_VTABLE || stall_u32(m + ADDR_POPULATION_REALM) != realm))
            m = 0;
        observe(realm, m, NULL);
        // Run of 2026-10-23: the server spawned 75 cars and 300 pedestrians, the client none. 10 s after the server has
        // cars, count the client's ghosts (copies of server entities) once: a handful means the server sends nothing,
        // hundreds pending (+0x78 & 2) means they arrive but are never created. Read only, game thread.
        // Repeated every 30 s (4 times): the server's ghost send state beside it (fields of diagnostics.c state 9): a
        // baseline-only connection would explain a client that got the level's ghosts but none spawned later.
        static unsigned long census_ms;
        static unsigned censuses;
        if (realm == 1 && m && censuses < 4 && vector_count(m + 0xa8) && vector_count(m + 0xa8) != ~0u) {
            if (!census_ms)
                census_ms = elapsed_ms() | 1;
            else if (elapsed_ms() - census_ms >= (censuses ? 30000ul : 10000ul)) {
                census_ms = elapsed_ms() | 1;
                uint64_t sg = g_base + ADDR_SERVER_GHOST_MANAGER, cg = g_base + ADDR_CLIENT_GHOST_MANAGER;
                rs_log("OrbiSkate: [+%lu ms] population: client ghost census #%u, server cars %u pedestrians %u; server phase %lu, "
                       "connections waiting for baseline %lu, with baseline %lu, send now %lu; client ghost +0x7c80 %lu",
                       elapsed_ms(), censuses, vector_count(m + 0xa8), vector_count(m + 0xe8),
                       (unsigned long)stall_u32(stall_u64(g_client + 0xc8) + 0x3980), (unsigned long)stall_u32(sg + 0x7cc4),
                       (unsigned long)stall_u32(sg + 0x893c), (unsigned long)stall_u64(sg + 0x21b8),
                       (unsigned long)stall_u32(cg + 0x7c80));
                if (censuses++)
                    goto walk; // positions once
                // Does the server have a player for the connection? Player manager of each realm's context, read as the
                // mp probe reads the client's (players vector +0x4c8/+0x4d0, entry [+0x40] == 0 for the local one).
                for (uint32_t r = 0; r < 2; r++) {
                    uint64_t ctx = stall_u64(g_base + ADDR_REALM_CONTEXTS + 8 * r);
                    uint64_t pm = ctx && ctx != ~0ull ? stall_u64(ctx + stall_u32(g_base + ADDR_MP_PLAYER_MANAGER_OFFSET)) : 0;
                    // Players vector: client manager +0x4c8 (mp probe), server manager +0xc8 (its vtable slot 4,
                    // IDA 0x6090ea0, returns +0xc8; ReSkate reads the PC server manager there too).
                    uint32_t at = r ? 0xc8 : 0x4c8;
                    uint64_t pb = pm && pm != ~0ull ? stall_u64(pm + at) : 0, pe = pm && pm != ~0ull ? stall_u64(pm + at + 8) : 0;
                    uint64_t p0 = pe > pb && pe - pb < 0x1000 ? stall_u64(pb) : 0;
                    rs_log("OrbiSkate: population:   realm %u context 0x%lx (index %lu), player manager 0x%lx vtable IDA 0x%lx, "
                           "players %ld, first 0x%lx vtable IDA 0x%lx [+0x40] 0x%lx, bot +0x44 %lu spectator +0x70 %lu ready +0x2e3 %lu",
                           r, (unsigned long)ctx, (unsigned long)stall_u32(ctx + stall_u32(g_base + ADDR_CONTEXT_SYS_INDEX_OFFSET)),
                           (unsigned long)pm, (unsigned long)(stall_u64(pm) - g_base + 0x400000),
                           pe >= pb && pe - pb < 0x1000 ? (long)((pe - pb) / 8) : -1L, (unsigned long)p0,
                           (unsigned long)(stall_u64(p0) - g_base + 0x400000), (unsigned long)stall_u32(p0 + 0x40),
                           (unsigned long)stall_u8(p0 + 0x44), (unsigned long)stall_u8(p0 + 0x70), (unsigned long)stall_u8(p0 + 0x2e3));
                }
                log_actor_positions("server car", m + 0xa8);
                log_actor_positions("server pedestrian", m + 0xe8);
            walk:
                probe_pending_ghosts(g_base + ADDR_CLIENT_GHOST_MANAGER);
            }
        }
        if (!write || !m || wait || (stall_u8(m + ADDR_POPULATION_TRAFFIC) == 1 && stall_u8(m + ADDR_POPULATION_TRAFFIC + 1) == 1))
            continue;
        *(volatile uint8_t *)(m + ADDR_POPULATION_TRAFFIC) = 1;
        *(volatile uint8_t *)(m + ADDR_POPULATION_TRAFFIC + 1) = 1;
        observe(realm, m, " written 1/1:");
    }
}
#else
void update_population(void) {}
#endif
