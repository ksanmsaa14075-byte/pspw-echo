// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Observe-only: logs the game's VFS file-exists tests under /LCU (mods_layer); install time.
void hook_mods_layer_trace(void);
// Mounts /data/OrbiSkate/mods as VFS /mods and moves the Patch layer prefix to /mods/patch/ (mods_layer); install
// time, before the layout bootstrap.
void hook_mods_layer_prefix(void);
