// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bytecheck + install hot-path / probe hooks (cfg noclip_hooks). Safe to call again. */
void hook_noclip(void);

/* Status for a future menu. */
typedef struct {
    int physics_bytes_ok;
    int motion_bytes_ok;
    int physics_hooked;
    int motion_hooked;
    int step_hooked;
    int apply_state_hooked;
    int noclip_armed;
    float fly_speed;
    uint64_t physics_calls;
    uint64_t motion_calls;
    uint64_t step_calls;
    uint64_t apply_state_calls;
    uint64_t apply_ok;
    uint64_t apply_fail;
    uint64_t sticky_core;
    uint32_t last_board_parts;
    uint32_t last_rig_parts;
    char status[96];
} RsNoclipStatus;

void rs_noclip_fill_status(RsNoclipStatus *out);
void rs_noclip_set_armed(int on);
void rs_noclip_set_fly_speed(float speed);
/* Stick/trigger flight input (−1..1). World vel is built from skater look basis. */
void rs_noclip_set_flight_input(float right, float forward, float up, int boost);
/* Legacy world velocity (clears stick input). Prefer set_flight_input. */
void rs_noclip_set_desired_vel(float x, float y, float z);
/* One-shot velocity added to the skater (not the board) at the next physics step, off-board only. */
void rs_skater_boost(float forward, float up);
/* Sync armed from cfg; no-op when menu open (overlay owns stick → vel). */
void rs_noclip_on_tick(int menu_open);

#ifdef __cplusplus
}
#endif
