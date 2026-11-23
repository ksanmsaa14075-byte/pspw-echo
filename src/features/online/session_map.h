// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Everyone in an online session is on the host's map (ReSkate Session observe_local_world / world_state): the host
// publishes the travel destination it is on, a guest travels there on joining and whenever it changes, and a guest's own
// travel is refused. Config key `mp_host_map`.

// Client tick (game thread).
void session_map_tick(uint64_t client);
// Any thread (travel natives, expression hooks, menu): 0 refuses a travel to destination `index` (travel.c indexes), with a
// notification. Outside a session, as the host, or before our role is known: 1, except for a custom map (refused in any
// session).
int session_map_allows_travel(int index);
// Travel destination (travel.c index) of the level we are on, -1 if unknown or not in a level; any thread.
int session_map_here(void);
// 1 while we are a guest in a session (the menu says travel follows the host).
int session_map_guest(void);
