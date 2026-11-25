// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// rc2_null_guard: a NULL bindless descriptor in a command list gets a zeroed one at the end-of-frame copy (plugin_load).
void hook_rc2_null_guard(void);
