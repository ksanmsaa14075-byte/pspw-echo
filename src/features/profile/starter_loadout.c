// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// --- Starter loadout (notes/re/profile_onboarding_starter.md), as ReSkate's initialize_starter_from_expression. ---
// On a new offline profile the pre-spawn configuration never fills the loadout manager. ReSkate borrows the three authored
// templates from the InitRecipeTemplates expression's constants when that expression starts. Here the expression hooks only
// record them; rs_init_starter_loadout is called from the client tick.
#define RS_INIT_RECIPE_TEMPLATES_KEY 0x6ba0e33eu
static const struct {
    const char *name;
    uint32_t key, version;
} RS_STARTER_TEMPLATES[3] = {
    {"CASRecipeTemplate", 2759515148u, 2},
    {"SkateboardRecipeTemplate", 1583459055u, 1},
    {"MiscUserDataRecipeTemplate", 995494888u, 1},
};
static volatile int g_starter_state; // 0 waiting, 1 busy, 2 templates recorded, 3 done or refused
static uint64_t g_starter_templates[3];

typedef void (*init_starter_loadout_fn)(uint32_t, const uint64_t *, const uint64_t *);

static int starter_template_ok(uint64_t res, int i, int log) {
    char name[64];
    read_cstr(stall_u64(res + ADDR_TEMPLATE_NAME), name, sizeof(name));
    uint64_t key = stall_u32(res + ADDR_TEMPLATE_KEY), version = stall_u32(res + ADDR_TEMPLATE_VERSION);
    int ok = strcmp(name, RS_STARTER_TEMPLATES[i].name) == 0 && key == RS_STARTER_TEMPLATES[i].key &&
             version == RS_STARTER_TEMPLATES[i].version;
    if (log)
        rs_log("OrbiSkate:   template %d at 0x%lx: type Ghidra 0x%lx, name '%s', key %lu, version %lu: %s", i,
               (unsigned long)res, (unsigned long)ghidra(stall_u64(res + 8)), name, (unsigned long)key,
               (unsigned long)version, ok ? "OK" : "MISMATCH");
    return ok;
}

// Runs for every expression on several threads: the key test reads two fields the VM itself reads next.
void starter_from_expression(uint64_t vm, uint32_t pc) {
    if (pc || g_starter_state)
        return;
    uint64_t current = *(const volatile uint64_t *)(vm + ADDR_VM_RESOURCE);
    if (!current || *(const volatile uint32_t *)(current + ADDR_EXPRESSION_KEY) != RS_INIT_RECIPE_TEMPLATES_KEY ||
        !__sync_bool_compare_and_swap(&g_starter_state, 0, 1))
        return;
    uint64_t instance = stall_u64(vm + ADDR_VM_INSTANCE), constants = stall_u64(instance + ADDR_INSTANCE_CONSTANTS);
    rs_log("OrbiSkate: [+%lu ms] starter_loadout: InitRecipeTemplates (vm 0x%lx, resource 0x%lx), instance resource 0x%lx, "
           "constants 0x%lx", elapsed_ms(), (unsigned long)vm, (unsigned long)current, (unsigned long)stall_u64(instance),
           (unsigned long)constants);
    dump_bytes("expression layout +0x20", current + ADDR_EXPRESSION_LAYOUT, 40);
    int ok = stall_u64(instance) == current && constants != ~0ull && constants;
    for (int i = 0; ok && i < 3; i++) {
        g_starter_templates[i] = stall_u64(constants + 8 + 8 * i) & ~4ull;
        ok = starter_template_ok(g_starter_templates[i], i, 1);
    }
    if (!ok)
        rs_log("OrbiSkate: starter_loadout: templates not recognised, loadout left as is");
    __sync_synchronize();
    g_starter_state = ok ? 2 : 3;
}

// Game thread only. ReSkate's manager checks ([mgr] state 0, +0x198 model, +0x1b0 binding) are not verified on PS4: logged.
void init_starter_loadout(void) {
    if (g_starter_state != 2)
        return;
    g_starter_state = 3;
    uint64_t mgr = stall_u64(g_base + ADDR_LOADOUT_MANAGER), arr = stall_u64(mgr + ADDR_LOADOUT_ARRAY);
    uint64_t count = arr == ~0ull ? ~0ull : stall_u32(arr - 4) & 0x7fffffff;
    rs_log("OrbiSkate: [+%lu ms] starter_loadout: manager 0x%lx, [mgr] 0x%lx, +0x198 0x%lx, +0x1b0 0x%lx, loadout count %lu",
           elapsed_ms(), (unsigned long)mgr, (unsigned long)stall_u32(mgr), (unsigned long)stall_u64(mgr + 0x198),
           (unsigned long)stall_u64(mgr + 0x1b0), (unsigned long)count);
    if (!mgr || mgr == ~0ull || count != 0) {
        rs_log("OrbiSkate: starter_loadout: no manager or loadout already set, nothing called");
        return;
    }
    for (int i = 0; i < 3; i++)
        if (!starter_template_ok(g_starter_templates[i], i, 0)) {
            rs_log("OrbiSkate: starter_loadout: template %d changed since recorded, nothing called", i);
            return;
        }
    // Engine array: capacity at p-8, count at p-4, then 16-byte {template, presets} entries. No preset: the empty array.
    static struct {
        uint32_t capacity, count;
        uint64_t entries[6];
    } definitions;
    definitions.capacity = definitions.count = 3;
    for (int i = 0; i < 3; i++) {
        definitions.entries[2 * i] = g_starter_templates[i];
        definitions.entries[2 * i + 1] = g_base + ADDR_EMPTY_ARRAY;
    }
    const uint64_t list = (uint64_t)definitions.entries, no_preset = 0;
    ((init_starter_loadout_fn)(g_base + find_site("init_starter_loadout")->offset))(0, &list, &no_preset);
    arr = stall_u64(mgr + ADDR_LOADOUT_ARRAY);
    rs_log("OrbiSkate: [+%lu ms] starter_loadout: rs_init_starter_loadout called, loadout count now %lu", elapsed_ms(),
           (unsigned long)(arr == ~0ull ? ~0ull : stall_u32(arr - 4) & 0x7fffffff));
}
