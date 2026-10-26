// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

// Update of the plugin itself (no game address, no hook): the release workflow keeps updates.txt, as an asset of the
// release on the fixed tag `update`, naming the .prx of the version's own release. At every start, then every six hours,
// this module compares that version with RS_VERSION,
// downloads the build into /data/OrbiSkate/update/, verifies it and installs it at once over the loaded plugin (the
// running file is already mapped, so the rename is safe): the next start of the game runs it, and the boot toast says so.
enum {
    UPDATE_IDLE = 0,    // nothing checked yet (boot)
    UPDATE_CURRENT,     // this build is the newest one the manifest knows
    UPDATE_AVAILABLE,   // newer version published, not downloaded (auto_update off, or the download failed)
    UPDATE_DOWNLOADING, // fetching the new .prx
    UPDATE_STAGED,      // downloaded and verified: on disk, the next start of the game runs it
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
