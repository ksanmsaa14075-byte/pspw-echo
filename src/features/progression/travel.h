// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

void hook_travel(void);
void update_travel(uint64_t client);
void travel_from_expression(uint64_t vm, int after);
// Local destinations for a menu: the ferry catalog, a few map-only extras, then the mods' custom maps (from
// travel_custom_first() on). Game thread only.
int travel_destination_count(void);
int travel_custom_first(void);
const char *travel_destination_name(int index);
const char *travel_destination_id(int index);
const char *travel_destination_mod(int index); // a custom map's mod folder (its icon.png), else ""
int travel_queue_destination(int index); // 0 if refused (one already queued, or a session guest: session_map.c)
int travel_level_index(const char *asset);
