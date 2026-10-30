// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

extern volatile int g_expr_hook_installed, g_expr_profiled_hook_installed;
extern volatile int g_track_expressions;
volatile uint64_t *expression_slot(void);
void note_offline_answer(const char *native);
void hook_expressions(void);
