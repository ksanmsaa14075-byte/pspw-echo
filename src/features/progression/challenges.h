// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

void update_challenge_requests(void);
void hook_challenge_requests(void);
void probe_challenge_owner(uint64_t client);
void hydrate_challenges(uint64_t client);
void deliver_challenge_completion(uint64_t vm, uint32_t pc);
