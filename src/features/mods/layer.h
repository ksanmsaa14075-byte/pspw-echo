// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Mods phase 0: copies /data/OrbiSkate/mods/lcu/* into /download0/LCU/ (mods_layer). Own thread; next boot reads them.
void mods_layer_start(void);

// Observe-only: logs the game's VFS file-exists tests under /LCU (mods_layer); install time.
void hook_mods_layer_trace(void);
// Moves the Patch layer prefix to /LCU/Patch/ (mods_layer); install time, before the layout bootstrap.
void hook_mods_layer_prefix(void);
