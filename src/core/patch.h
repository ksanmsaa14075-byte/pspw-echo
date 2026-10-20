// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

void verify_sites(void);
// Replaces the GOT slot behind a game import stub (`jmp [rip+rel32]`, ADDR_SITES entry `site_name`) after checking the stub bytes.
// Returns 1 when the slot now holds `hook`; *orig is the function that was there.
int hook_got_import(const char *name, const char *key, const char *site_name, void *hook, void **orig);
void apply_patch(const char *name, const char *key, uintptr_t target, const uint8_t *expected, size_t expected_len, uintptr_t expected_at, const uint8_t *patch, size_t patch_len);
const AddrSite *find_site(const char *name);
uint64_t checked_site(const AddrSite *site, const char *name);
uint64_t checked_function(const char *name);
void install_logging_hook(const char *name, const char *site_name, Detour *det, void *hook, const uint8_t *displaced, size_t displaced_len, volatile int *installed);
