// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#define RS_SPLASH_LEVEL "levels/Game/DingoLevel_Splash/DingoLevel_Splash"
#define RS_ROOT_LEVEL "Levels/Game/DingoLevel_Root/DingoLevel_Root"
#define RS_BAM_LEVEL "levels/game/BAM_LevelRoot/BAM_LevelRoot"

int ieq(const char *a, const char *b);
void log_description(uint64_t d);
int request_level(uint64_t client, const char *lm_path, const char *lm_start);
void request_menu_bam(uint64_t client);
void request_baseline(uint64_t client);
void hook_local_level_request(void);
