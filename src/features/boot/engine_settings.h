// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

uint64_t settings_object(uint64_t type, uint64_t *cache);
void apply_engine_settings(void);
