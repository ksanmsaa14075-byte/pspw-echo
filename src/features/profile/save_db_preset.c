// SPDX-License-Identifier: GPL-3.0-or-later

#include "features/profile/save_db_internal.h"

// ---- Selected skater preset (ReSkate Store::selected_cosmetic_preset): customization.selected_preset_index, in the
// profile_extensions row 'customization' (ReSkate database_codec: what no table holds stays in that JSON). Loaded once;
// skater_slots.c records the slot the player picks and selects it again after the next start. ----

static int g_preset;
static int g_preset_dirty;

int save_db_selected_preset(void) {
    if (g_events_state == 0)
        return -1;
    events_lock();
    int v = g_preset;
    events_unlock();
    return v;
}

int save_db_set_selected_preset(int index) {
    if (g_events_state != 1 || index < 0 || index >= 10) // ReSkate's bound: 10 presets
        return 0;
    events_lock();
    if (g_preset != index)
        g_preset = index, g_preset_dirty = 1;
    events_unlock();
    return 1;
}

// json_set keeps whatever else ReSkate put in the row.
void flush_selected_preset(sqlite3 *db) {
    events_lock();
    int dirty = g_preset_dirty, v = g_preset;
    g_preset_dirty = 0;
    events_unlock();
    if (!dirty)
        return;
    sqlite3_stmt *st = NULL;
    int ok = sqlite3_prepare_v2(db, "INSERT INTO profile_extensions VALUES('customization',json_object('selected_preset_index',?1)) "
                                    "ON CONFLICT(section) DO UPDATE SET value_json=json_set(value_json,'$.selected_preset_index',?1)",
                                -1, &st, NULL) == SQLITE_OK;
    if (ok) {
        sqlite3_bind_int(st, 1, v);
        ok = sqlite3_step(st) == SQLITE_DONE;
    }
    sqlite3_finalize(st);
    if (!ok) {
        rs_log("OrbiSkate: save db: selected preset not saved, retrying: %s", sqlite3_errmsg(db));
        events_lock();
        g_preset_dirty = 1;
        events_unlock();
        return;
    }
    rs_log("OrbiSkate: save db: selected preset %d saved", v);
}

void load_selected_preset(sqlite3 *db) {
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "SELECT json_extract(value_json,'$.selected_preset_index') FROM profile_extensions "
                               "WHERE section='customization'", -1, &st, NULL) != SQLITE_OK) {
        rs_log("OrbiSkate: save db: cannot read the selected preset: %s", sqlite3_errmsg(db));
        return;
    }
    if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) == SQLITE_INTEGER) {
        int v = sqlite3_column_int(st, 0);
        events_lock();
        g_preset = v >= 0 && v < 10 ? v : 0;
        events_unlock();
        rs_log("OrbiSkate: save db: selected preset %d", g_preset);
    }
    sqlite3_finalize(st);
}
