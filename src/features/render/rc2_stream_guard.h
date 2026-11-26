// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// rc2_stream_guard: a program reading a vertex stream its packet lacks gets empty streams at the replay (plugin_load).
void hook_rc2_stream_guard(void);
