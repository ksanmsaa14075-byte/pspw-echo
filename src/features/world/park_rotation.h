// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Client tick (game thread): with park_randomize on, a random layout in each San Vansterdam lot, once per boot. */
void park_rotation_tick(void);
const char *rs_park_rotation_status(void);

#ifdef __cplusplus
}
#endif
