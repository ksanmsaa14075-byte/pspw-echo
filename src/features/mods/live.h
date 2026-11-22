// SPDX-License-Identifier: GPL-3.0-or-later
// Mods in game (src/modmerge/live.cpp): the launcher's catalog (Thunderstore, ReSkate community) and install, the load
// order in /data/OrbiSkate/mods/mods.json, and the live merge (ReSkate live_mods.cpp) into the patch the game mounted.
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

int  mods_install(const char *mod_id);          // download from the catalog + enable in mods.json; 0 = ok (blocking, call off the game thread)
void mods_request_apply(bool reload_level);     // schedule a live merge on the worker thread
bool mods_busy(void);                           // a merge is running
int  mods_enabled_json(char *out, unsigned n);  // JSON array of enabled mods [{"id":..,"version":..}], returns length or -1

// The rest serves the menu (MODS page), the overlay toast and client_tick. Any thread unless said otherwise.
int mods_status(char *out, unsigned n); // 1 while a merge runs, `out` = "Merging <mod>..."
int mods_take_reload(void);             // client_tick, game thread: 1 once after an applied merge asked for a reload
int mods_job_running(void);             // an install, catalog fetch or apply job is running
int mods_message(char *out, unsigned n); // the last job's result for the menu; returns a serial that grows per message
unsigned mods_serial(void);             // grows whenever the installed mods or mods.json change

// Catalog: fetched on a job thread. state 0 never asked, 1 loading, 2 ready, 3 failed.
typedef struct {
    char id[72]; // Thunderstore full_name, also the mod's folder
    char title[72];
    char owner[48];
    char version[24];
    char description[200];
    unsigned long long size, downloads;
    bool installed;
} ModsPackage;
void mods_catalog_request(void);
int mods_catalog_state(void);
int mods_catalog_count(void);
int mods_catalog_get(int i, ModsPackage *out); // 0 = ok
void mods_install_async(const char *mod_id);

// mods.json order (highest priority first) and the mods on disk, as the launcher keeps them.
typedef struct {
    char name[72];
    char version[24];
    bool enabled;
} ModsRow;
int mods_installed(ModsRow *rows, int max);        // reads the disk: not every frame
int mods_set_enabled(const char *name, bool on);   // 0 = ok, -1 busy or failed
int mods_move(const char *name, int delta);        // -1 up (higher priority), +1 down; 0 = ok

#ifdef __cplusplus
}
#endif
