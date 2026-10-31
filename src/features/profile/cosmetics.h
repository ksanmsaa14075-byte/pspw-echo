// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "features/profile/save_db.h"

void update_cosmetics(void);
int cosmetics_owned_objects(const char **keys, const char **families, const SaveDbCosmetic **entries, int max);
const char *cosmetics_build_kit_key(uint32_t hash);
uint32_t cosmetics_build_kit_hash(const char *key);
int cosmetics_item(uint32_t hash, const char **key, const char **category, const char **title);
