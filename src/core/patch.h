// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

void verify_sites(void);
void apply_patch(const char *name, const char *key, uintptr_t target, const uint8_t *expected, size_t expected_len, uintptr_t expected_at, const uint8_t *patch, size_t patch_len);
const AddrSite *find_site(const char *name);
uint64_t checked_site(const AddrSite *site, const char *name);
uint64_t checked_function(const char *name);
void install_logging_hook(const char *name, const char *site_name, Detour *det, void *hook, const uint8_t *displaced, size_t displaced_len, volatile int *installed);
