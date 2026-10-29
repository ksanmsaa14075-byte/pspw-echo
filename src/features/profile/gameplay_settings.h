// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

void hook_gameplay_settings(void);
void gameplay_settings_tick(void);
void gameplay_note_expression(uint64_t vm, int end);
int gameplay_user_edit(void);
