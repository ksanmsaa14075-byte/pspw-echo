// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Bytecheck + install the physics state selector hook (cfg no_bail_hooks). The filter itself follows cfg "no_bail". */
void hook_no_bail(void);
int rs_no_bail_hooked(void);
unsigned long long rs_no_bail_filtered(void);

#ifdef __cplusplus
}
#endif
