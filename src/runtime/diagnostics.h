// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

uint64_t ghost_level_id(uint64_t mgr);
extern volatile int g_watcher_started;
void probe_pending_ghosts(uint64_t mgr);
void read_sso(uint64_t s, char *out, size_t n);
void probe_playgo(void);
extern volatile int g_trace_on;
void trace_expression(uint64_t vm, uint32_t pc);
void probe_expressions(void);
void probe_travel_graphs(void);
