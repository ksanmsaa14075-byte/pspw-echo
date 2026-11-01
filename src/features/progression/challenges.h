// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

void update_challenge_requests(void);
void hook_challenge_requests(void);
void probe_challenge_owner(uint64_t client);
void hydrate_challenges(uint64_t client);
void deliver_challenge_completion(uint64_t vm, uint32_t pc);
void resolve_challenge_texts(void);
// The localized name (description 0) or description (1) of catalog entry `index`, NULL until resolved or when missing.
const char *challenge_text(int index, int description);
