// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// unlock_slots=1: ReSkate Extension/Skater/skater_slot_override.cpp. Offline the preset selector has no slot to add:
// like the live game, three presets are free and ten exist (the rest stay locked: extra slots were bought). Settings
// first, then the slot count once the preset UI bindings exist, then a first selection if none is made
// (notes/re/skater_slot_override.md). The slot the player picks is saved (save_db_preset.c) and is the first selection
// after the next start, as ReSkate (local_customization_selected_preset, observe_local_customization_selection).

#if defined(ADDR_SETTINGS_REGISTRY)
#define RS_SLOT_TARGET 10
#define RS_SLOT_FREE 3
#define RS_SLOT_ENTRY 0x48

typedef void (*slot_resize_fn)(uint64_t manager, uint32_t count);
typedef void (*slot_select_fn)(uint64_t manager, uint32_t index);
typedef uint64_t (*model_value_fn)(uint64_t model, uint64_t handle, uint8_t, uint8_t);

static uint64_t g_game_settings_cache; // the game updates it like its own caches (settings_lookup keeps the pointer)

static void set_u8(uint64_t at, uint8_t v) {
    if (*(volatile uint8_t *)at != v)
        *(volatile uint8_t *)at = v;
}

// Selected slot: the uint32 the select native publishes at the +0x1b0 binding of the manager's model, -1 if none.
static int32_t selected_slot(uint64_t manager, model_value_fn value) {
    uint64_t model = stall_u64(manager + 0x198), binding = stall_u64(manager + 0x1b0);
    uint64_t v = model && binding ? value(model, binding, 0, 0) : 0;
    return v ? (int32_t)stall_u32(v) : -1;
}

void maintain_skater_slots(void) {
    static int s_state; // 0 unchecked, 1 ready, -1 off
    static slot_resize_fn s_resize;
    static slot_select_fn s_select;
    static model_value_fn s_value;
    static uint64_t s_logged_manager;
    if (s_state < 0 || !cfg_enabled("unlock_slots"))
        return;
    if (!s_state) {
        s_resize = (slot_resize_fn)checked_function("skater_slot_resize");
        s_select = (slot_select_fn)checked_function("skater_slot_select");
        s_value = (model_value_fn)checked_function("model_value");
        s_state = s_resize && s_select && s_value ? 1 : -1;
        if (s_state < 0) {
            rs_log("OrbiSkate: skater_slots: a function MISMATCH, feature off");
            return;
        }
    }
    uint64_t loadout = settings_object(g_base + ADDR_LOADOUT_SETTINGS_TYPE, (uint64_t *)(g_base + ADDR_LOADOUT_SETTINGS_CACHE));
    uint64_t game = settings_object(g_base + ADDR_GAME_SETTINGS_TYPE, &g_game_settings_cache);
    if (!loadout || !game)
        return;
    // MaxSkaterLoadoutCount is observed, not written: the manager constructor already sized its storage with it.
    if (stall_u32(loadout + 0x4c) != RS_SLOT_TARGET) {
        rs_log("OrbiSkate: skater_slots: MaxSkaterLoadoutCount %u, not %u, feature off", (unsigned)stall_u32(loadout + 0x4c),
               RS_SLOT_TARGET);
        s_state = -1;
        return;
    }
    if (stall_u32(loadout + 0x48) != RS_SLOT_FREE)
        *(volatile uint32_t *)(loadout + 0x48) = RS_SLOT_FREE; // MinSkaterLoadoutCount
    set_u8(loadout + 0x53, 0);                                 // ForceOwnMaxSlots
    set_u8(game + 0x78, 1);                                    // ShowPrototypeCASSlots
    set_u8(game + 0x49, 1);                                    // ShowNewCharacterPresetSelector

    uint64_t manager = stall_u64(g_base + ADDR_LOADOUT_MANAGER);
    if (!manager || manager == ~0ull || !readable(manager, 0x1c8, NULL, NULL))
        return;
    uint32_t machine = stall_u32(manager), count = stall_u32(manager + 0x150);
    uint64_t begin = stall_u64(manager + 0x18), end = stall_u64(manager + 0x20), cap = stall_u64(manager + 0x28);
    if (machine > 7 || count > RS_SLOT_TARGET || !begin || begin > end || end > cap || (end - begin) % RS_SLOT_ENTRY ||
        (cap - begin) % RS_SLOT_ENTRY || (cap - begin) / RS_SLOT_ENTRY > RS_SLOT_TARGET || !stall_u64(manager + 0x198))
        return;
    // The constructor creates the slot-list bindings (+0x1a0, +0x1a8) before it waits for the remote inventory.
    if (!stall_u64(manager + 0x1a0) || !stall_u64(manager + 0x1a8))
        return;
    if (count != RS_SLOT_TARGET) {
        s_resize(manager, RS_SLOT_TARGET);
        rs_log("OrbiSkate: [+%lu ms] skater_slots: manager 0x%lx, %u slot(s) resized to %u", elapsed_ms(),
               (unsigned long)manager, count, (unsigned)stall_u32(manager + 0x150));
    }
    // A first selection builds every slot up to it from its saved outfit; never replace a selection the game made.
    int32_t selected = selected_slot(manager, s_value);
    if (!stall_u64(manager + 0x1b0) || selected != -1) {
        if (selected >= 0 && cfg_enabled("save_db"))
            save_db_set_selected_preset(selected); // records a change only
        if (s_logged_manager != manager) {
            s_logged_manager = manager;
            rs_log("OrbiSkate: [+%lu ms] skater_slots: manager 0x%lx, %u slot(s), selected %d", elapsed_ms(),
                   (unsigned long)manager, (unsigned)stall_u32(manager + 0x150), selected_slot(manager, s_value));
        }
        return;
    }
    uint64_t categories = stall_u64(manager + 8);
    uint32_t category_count = categories ? stall_u32(categories - 4) & 0x7fffffff : 0;
    if (!category_count || category_count > 64)
        return;
    // ReSkate also waits (up to 60 s) for its cosmetics catalog, because its outfit load checks every item against it;
    // loadouts.c applies the saved outfit without that check, so only the appearance manager has to exist. The 60 s
    // wait kept the default skater on screen after every level load.
    uint64_t appearance = stall_u64(g_base + ADDR_APPEARANCE_MANAGER);
    if (!appearance || appearance == ~0ull || !readable(appearance, 8, NULL, NULL))
        return;
    // The saved slot: wait for the save thread to load it (without save_db, slot 0).
    int saved = cfg_enabled("save_db") ? save_db_selected_preset() : 0;
    if (saved < 0)
        return;
    uint32_t index = (uint32_t)saved < stall_u32(manager + 0x150) ? (uint32_t)saved : 0;
    s_select(manager, index);
    rs_log("OrbiSkate: [+%lu ms] skater_slots: first selection on manager 0x%lx: slot %u asked (saved %d), slot %d selected",
           elapsed_ms(), (unsigned long)manager, (unsigned)index, saved, selected_slot(manager, s_value));
}
#else
void maintain_skater_slots(void) {}
#endif
