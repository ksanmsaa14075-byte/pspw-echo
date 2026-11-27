// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// chunk_guid_guard (on by default): bounds rs_chunk_guid_lookup's open-addressed probe so a chunk GUID that is not
// registered on PS4 returns not-found (0) instead of spinning (hang) or faulting on a garbage resolver result (segfault).
// Logs the missing GUID so the merge can be told to keep that chunk.
void hook_chunk_guid_guard(void);
