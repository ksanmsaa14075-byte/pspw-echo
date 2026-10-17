// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

extern volatile int g_menu_hook_installed, g_exec_hook_installed;
extern volatile unsigned long g_menu_calls, g_exec_calls;
extern volatile size_t g_menu_graph_count;
void hook_menu_expression(void);
extern volatile int g_on_splash, g_session_fail_seen;
void hook_menu_execute(void);
