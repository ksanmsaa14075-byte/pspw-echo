// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/profile/worn_items.h"

// ReSkate worn_board / worn_outfit (Extension/Customization/worn_items.cpp): the recipes of the selected skater preset (the
// first when none is selected), the board recipe's parts labelled by slot, every other item by its catalog category.
// Preset records: [manager + 0x18] + index * 0x48, each starting with its current vector<Recipe> (rs_skater_slot_select passes
// that record to rs_save_cosmetic; notes/re/skater_slot_override.md step 7, notes/re/profile_cosmetic_loadouts.md layouts).
// Not ported: ReSkate's outfit_kind filter and head-to-foot order (body, hair and tattoos are listed too), the item grid
// titles of item_browser (mods are phase 3).

static volatile int g_lock;
static WornItem g_rows[RS_WORN_MAX];
static int g_count = -1, g_preset = -1;

int worn_items_copy(WornItem *out, int max, int *preset) {
    while (__sync_lock_test_and_set(&g_lock, 1))
        ;
    int n = g_count < max ? g_count : max;
    if (n > 0)
        memcpy(out, g_rows, (size_t)n * sizeof(WornItem));
    *preset = g_preset;
    __sync_lock_release(&g_lock);
    return n;
}

#if defined(ADDR_LOADOUT_MANAGER) && defined(ADDR_RECIPE_TEMPLATE_KEY)
#define RS_PRESET_ENTRY 0x48
#define RS_PRESET_MAX 10
// Data constants from ReSkate (Fit Check's `turnaround parts` on PC): checked against the PS4 recipes by the log line below.
#define RS_BOARD_TEMPLATE 0x5e61aaefu
static const struct {
    uint32_t slot;
    const char *label;
} k_board_slots[] = {{0x66071628u, "Deck"}, {0x755d5ee0u, "Grip tape"}, {0x976f18c4u, "Grip cutout"},
                     {0x0add98beu, "Trucks"}, {0xc83bb94eu, "Wheels"}};

typedef uint64_t (*model_value_fn)(uint64_t model, uint64_t handle, uint8_t, uint8_t);

// An item's name as ReSkate's item_title: catalog title, else the key without Own_ and with spaces.
static void item_name(const char *key, const char *title, uint32_t hash, char *out, size_t cap) {
    if (title && title[0]) {
        snprintf(out, cap, "%s", title);
        return;
    }
    if (!key[0]) {
        snprintf(out, cap, "#%08x", hash);
        return;
    }
    snprintf(out, cap, "%s", (key[0] | 32) == 'o' && (key[1] | 32) == 'w' && (key[2] | 32) == 'n' && key[3] == '_' ? key + 4 : key);
    for (char *c = out; *c; c++)
        if (*c == '_')
            *c = ' ';
}

void worn_items_tick(void) {
    static model_value_fn s_value;
    static int s_state; // 0 unchecked, 1 ready, -1 off
    static uint32_t s_logged_sum;
    if (s_state < 0)
        return;
    if (!s_state) {
        s_value = (model_value_fn)checked_function("model_value");
        s_state = s_value ? 1 : -1;
        if (!s_value) {
            rs_log("OrbiSkate: worn_items: model_value MISMATCH, feature off");
            return;
        }
    }
    uint64_t manager = stall_u64(g_base + ADDR_LOADOUT_MANAGER);
    if (!manager || manager == ~0ull || !readable(manager, 0x1c8, NULL, NULL))
        return;
    uint64_t begin = stall_u64(manager + 0x18), end = stall_u64(manager + 0x20);
    if (!begin || end <= begin || (end - begin) % RS_PRESET_ENTRY || (end - begin) / RS_PRESET_ENTRY > RS_PRESET_MAX)
        return;
    int32_t count = (int32_t)((end - begin) / RS_PRESET_ENTRY), preset = -1;
    // Selected slot: the uint32 the select native publishes at the +0x1b0 binding of the manager's model (skater_slots.c).
    uint64_t model = stall_u64(manager + 0x198), binding = stall_u64(manager + 0x1b0);
    uint64_t v = model && binding ? s_value(model, binding, 0, 0) : 0;
    if (v)
        preset = (int32_t)stall_u32(v);
    if (preset < 0 || preset >= count)
        preset = 0;
    uint64_t record = begin + (uint64_t)preset * RS_PRESET_ENTRY, rb = 0, re = 0;
    if (!read_u64(record, &rb) || !read_u64(record + 8, &re) || !rb || re < rb || (re - rb) % 0x28 || (re - rb) / 0x28 > 16 ||
        !readable(rb, re - rb, NULL, NULL))
        return;

    WornItem rows[RS_WORN_MAX];
    int n = 0;
    uint32_t sum = 2166136261u;
    char line[512];
    size_t at = 0;
    for (uint64_t r = rb; r < re; r += 0x28) {
        uint64_t res = stall_u64(r), items = stall_u64(r + 0x10);
        int64_t ni = native_count(items, 0x18, 256);
        if (!readable(res + ADDR_RECIPE_TEMPLATE_KEY, 8, NULL, NULL) || ni < 0)
            return;
        uint32_t tmpl = (uint32_t)stall_u32(res + ADDR_RECIPE_TEMPLATE_KEY);
        int board = tmpl == RS_BOARD_TEMPLATE;
        sum = (sum ^ tmpl) * 16777619u;
        if (at < sizeof(line))
            at += (size_t)snprintf(line + at, sizeof(line) - at, " | template 0x%08x:", tmpl);
        for (int64_t i = 0; i < ni; i++) {
            uint64_t item = items + (uint64_t)i * 0x18;
            uint32_t hash = (uint32_t)stall_u32(item + 0x10), slot = (uint32_t)stall_u32(item + 0x14);
            char asset[96];
            read_cstr(stall_u64(item), asset, sizeof(asset));
            if (at < sizeof(line))
                at += (size_t)snprintf(line + at, sizeof(line) - at, " %08x", slot);
            if (!hash && !asset[0])
                continue; // empty slot
            sum = (sum ^ hash ^ slot) * 16777619u;
            if (n == RS_WORN_MAX)
                continue;
            const char *key = asset, *category = NULL, *title = NULL, *label = NULL;
            if (!cosmetics_item(hash, &key, &category, &title))
                key = asset;
            for (size_t k = 0; board && k < sizeof(k_board_slots) / sizeof(k_board_slots[0]); k++)
                if (k_board_slots[k].slot == slot)
                    label = k_board_slots[k].label;
            WornItem *w = &rows[n++];
            if (label)
                snprintf(w->slot, sizeof(w->slot), "%s", label);
            else if (category && category[0])
                snprintf(w->slot, sizeof(w->slot), "%s", category);
            else
                snprintf(w->slot, sizeof(w->slot), "slot %08x", slot);
            item_name(key, title, hash, w->name, sizeof(w->name));
        }
    }
    sum = (sum ^ (uint32_t)preset) * 16777619u;
    while (__sync_lock_test_and_set(&g_lock, 1))
        ;
    memcpy(g_rows, rows, (size_t)n * sizeof(WornItem));
    g_count = n, g_preset = preset;
    __sync_lock_release(&g_lock);
    if (sum != s_logged_sum) {
        s_logged_sum = sum;
        rs_log("OrbiSkate: [+%lu ms] worn_items: preset %d of %d, %d item(s), recipe slots%s", elapsed_ms(), preset, count, n,
               line);
    }
}
#else
void worn_items_tick(void) {}
#endif
