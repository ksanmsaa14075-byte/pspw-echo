// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

void set_ready_byte(const char *name, uint64_t mgr, uint64_t present_off, uint64_t ready_off);
void notify_entitlements(uint64_t ent);
void local_profile_ready(uint64_t client);
