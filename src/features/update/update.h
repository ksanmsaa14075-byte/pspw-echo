// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

// Update of the plugin itself (no game address, no hook): the release workflow publishes updates.txt next to the other
// public files, naming the newest .prx and its SHA-256. On its own thread this module compares that version with
// RS_VERSION, downloads the build into /data/OrbiSkate/update/, verifies it and installs it over the loaded plugin at
// the next start of the game (the running file is already mapped, so the rename is safe).
enum {
    UPDATE_IDLE = 0,    // nothing checked yet (boot)
    UPDATE_CURRENT,     // this build is the newest one the manifest knows
    UPDATE_AVAILABLE,   // newer version published, not downloaded (auto_update off, or the download failed)
    UPDATE_DOWNLOADING, // fetching the new .prx
    UPDATE_STAGED,      // downloaded and verified: installed the next time the game starts
    UPDATE_UNPUBLISHED, // no manifest published yet (the release workflow writes it): this build is the newest
    UPDATE_FAILED,      // the check or the download failed (offline, bad manifest, bad checksum)
};

// plugin_load: installs a build staged by a previous run, then checks in the background (own thread, file I/O and HTTP
// only). Returns 1 if the thread started.
int update_start(void);
int update_state(void);
const char *update_state_text(void);
const char *update_version(void);   // RS_VERSION
const char *update_latest(void);    // newest version the manifest named, "" until a check has read one
void update_request_check(void);    // menu: check again now, without waiting for the next period
