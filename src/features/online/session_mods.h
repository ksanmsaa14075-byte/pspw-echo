// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Mods follow the session (session_mods.c): the host publishes its enabled mods, a guest installs the ones it lacks and
// merges them live, and waits for that before it follows the host's map. Config key `mp_host_mods`.

// Client tick (game thread): starts the worker thread the first time we are in a session.
void session_mods_tick(void);
// Any thread: 1 while the guest's follow-travel waits for the host's mods (installing or merging them, or not checked yet).
int session_mods_holding(void);
