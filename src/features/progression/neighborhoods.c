// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

void unlock_neighborhood_boundary(uint64_t vm, uint32_t pc) {
#if defined(HASH_EXPR_NEIGHBORHOOD_UNLOCK)
    // Runs for every expression on every thread: no syscall before the key test (readable() here stuttered the game).
    // The key read is the same as starter_from_expression's, a field the VM itself reads next.
    static int on = -1;
    if (on < 0)
        on = cfg_enabled("unlock_neighborhoods");
    if (pc || !on)
        return;
    uint64_t current = *(const volatile uint64_t *)(vm + ADDR_VM_RESOURCE);
    if (!current || *(const volatile uint32_t *)(current + ADDR_EXPRESSION_KEY) != HASH_EXPR_NEIGHBORHOOD_UNLOCK)
        return;

    uint32_t r14d = stall_u32(current + 0x20);
    r14d = (r14d + 0xf) & ~0xf;
    uint64_t registers = r14d + stall_u64(vm + 0x30);
    static volatile int s_hits;
    int hit = __sync_fetch_and_add(&s_hits, 1);
    if (readable(registers + 0x20, 16, NULL, NULL)) {
        if (hit < 6)
            rs_log("OrbiSkate: [+%lu ms] neighborhood_expr hit %d: vm 0x%lx regs 0x%lx r20=0x%x r28=0x%x",
                   elapsed_ms(), hit, (unsigned long)vm, (unsigned long)registers,
                   stall_u32(registers + 0x20), stall_u32(registers + 0x28));
        *(volatile uint32_t *)(registers + 0x28) = 1;
    } else if (hit < 6) {
        rs_log("OrbiSkate: neighborhood_expr hit %d: registers 0x%lx unreadable", hit, (unsigned long)registers);
    }
#endif
}

static void unlock_neighborhood_record(void *source) {
    if (!source || !readable((uint64_t)source, 0xc0, NULL, NULL))
        return;
    static const uint16_t str_offsets[] = {0x88, 0x80, 0x30, 0x20};
    int is_district = 0;
    for (int i = 0; i < 4; i++) {
        uint64_t p = 0;
        if (read_u64((uint64_t)source + str_offsets[i], &p) && p > 0x10000 && readable(p, 8, NULL, NULL)) {
            char name[64] = {0};
            read_cstr(p, name, sizeof(name));
            if (strstr(name, "neighbourhood") || strstr(name, "entertainment") ||
                strstr(name, "financial") || strstr(name, "historic") || strstr(name, "stadium")) {
                is_district = 1;
                break;
            }
        }
    }
    if (is_district) {
        static volatile int s_district_logs;
        if (__sync_fetch_and_add(&s_district_logs, 1) < 8)
            rs_log("OrbiSkate: [+%lu ms] neighborhoods: district record 0x%lx unlocked=%u rank=%u", elapsed_ms(),
                   (unsigned long)source, stall_u8((uint64_t)source + 0xbd), stall_u32((uint64_t)source + 0x74));
        *(volatile uint8_t *)((uintptr_t)source + 0xbd) = 1; // unlocked
        *(volatile uint8_t *)((uintptr_t)source + 0xbc) = 1;
        *(volatile uint8_t *)((uintptr_t)source + 0x3c) = 1;
        *(volatile uint32_t *)((uintptr_t)source + 0x74) = 10; // max rank
        *(volatile uint32_t *)((uintptr_t)source + 0x68) = 10; // max xp rank
        *(volatile uint8_t *)((uintptr_t)source + 0x78) = 1;  // at_max
    }
}

static Detour g_publish_detour;
static volatile int g_publish_hook_installed;
typedef uint8_t (*models_publish_fn)(uint64_t, uint32_t, uint64_t, void *);

#if defined(ADDR_MODEL_PUBLISH)
static uint8_t models_publish_hook(uint64_t model, uint32_t context, uint64_t type, void *source) {
    // Only neighborhood records: readable() is a syscall, and the game publishes UI models all the time.
    if (type == g_base + ADDR_NEIGHBORHOOD_RECORD_TYPE && cfg_enabled("unlock_neighborhoods"))
        unlock_neighborhood_record(source);
    return ((models_publish_fn)g_publish_detour.StubPtr)(model, context, type, source);
}
#endif

void hook_models_publish(void) {
#if defined(ADDR_MODEL_PUBLISH)
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x38, 0x01, 0x00, 0x00};
    install_logging_hook("unlock_neighborhoods", "models_publish", &g_publish_detour,
                         (void *)models_publish_hook, displaced, sizeof(displaced),
                         &g_publish_hook_installed);
#endif
}

typedef uint64_t (*get_model_fn)(uint32_t);
void unlock_active_neighborhoods(void) {
#if defined(ADDR_MODEL_GET) && defined(HASH_MODEL_DATABASE)
    // One full scan once the database is ready: models_publish_hook covers records published later. Scanning on every
    // tick lags the game. Game thread only, so a plain flag is enough.
    static int s_done;
    if (s_done || !cfg_enabled("unlock_neighborhoods"))
        return;
    get_model_fn get_fn = (get_model_fn)(g_base + ADDR_MODEL_GET);
    uint64_t model = get_fn(HASH_MODEL_DATABASE);
    static int s_logged_model, s_model_ticks;
    if (!s_logged_model && ++s_model_ticks > 40) { // calls, one per RS_TICK_MAINTENANCE_PERIOD ticks
        s_logged_model = 1;
        rs_log("OrbiSkate: [+%lu ms] neighborhoods: model 0x%lx buckets 0x%lx count %u", elapsed_ms(),
               (unsigned long)model, (unsigned long)(model && model != ~0ull ? stall_u64(model + 0x80) : 0),
               model && model != ~0ull ? stall_u32(model + 0x88) : 0);
    }
    if (!model || model == ~0ull || !readable(model, 0x90, NULL, NULL))
        return;
    uint64_t buckets = stall_u64(model + 0x80);
    uint32_t bucket_count = stall_u32(model + 0x88);
    if (!buckets || buckets == ~0ull || bucket_count == 0 || bucket_count > 0x100000)
        return;
    if (!readable(buckets, (size_t)bucket_count * 8, NULL, NULL))
        return;

    int unlocked_count = 0;
    for (uint32_t b = 0; b < bucket_count; b++) {
        uint64_t node = stall_u64(buckets + b * 8);
        while (node && node != ~0ull && readable(node, 0x18, NULL, NULL)) {
            uint64_t rec = stall_u64(node + 8);
            if (rec && rec != ~0ull) {
                if (readable(rec, 0xc0, NULL, NULL)) {
                    uint8_t prior = stall_u8(rec + 0xbd);
                    unlock_neighborhood_record((void *)rec);
                    if (prior == 0 && stall_u8(rec + 0xbd) == 1)
                        unlocked_count++;
                }
            }
            node = stall_u64(node + 0x10);
        }
    }
    s_done = 1;
    rs_log("OrbiSkate: [+%lu ms] neighborhoods: one-time scan of %u buckets done, %d district records unlocked",
           elapsed_ms(), bucket_count, unlocked_count);
#endif
}
