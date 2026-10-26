// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stddef.h>
#include <stdint.h>

// SHA-256 (FIPS 180-4), used by one thing: checking that a downloaded plugin is the build the release manifest names.
// No game address, no SDK call: pure C, so it is also built and tested on the host (scripts/check_sha256.sh).
typedef struct {
    uint32_t h[8];
    uint64_t len; // bytes hashed so far
    uint8_t buf[64];
    size_t n; // bytes waiting in buf
} RsSha256;

void rs_sha256_init(RsSha256 *c);
void rs_sha256_update(RsSha256 *c, const void *data, size_t len);
void rs_sha256_final(RsSha256 *c, uint8_t out[32]);
void rs_sha256_hex(const uint8_t digest[32], char out[65]); // 64 lower-case hex digits and a NUL

// Hashes a whole file in 16 KiB reads. `out_hex` (65 bytes) and `out_size` (may be NULL) are set only on success.
// Returns 1 on success, 0 if the file cannot be opened or read.
int rs_sha256_file(const char *path, char out_hex[65], uint64_t *out_size);
