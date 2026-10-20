// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

void patch_np_account_id(void);
void patch_login_manager(void);
void patch_flow(void);
void patch_readiness(void);
void patch_async_prepare(void);
void hook_async_prepare(void);
void patch_ea_block(void);
void hook_load_screen_exit(void);
