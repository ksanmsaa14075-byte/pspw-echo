#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Host check of src/core/sha256.c (the plugin's own SHA-256, used to verify a downloaded update).
# Builds the file unchanged with RS_HOST_TEST and compares it with the FIPS 180-4 vectors and with sha256sum.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

cat >"$TMP/main.c" <<'EOF'
#include <stdio.h>
#include <string.h>
#include "core/sha256.h"

static int failures;

static void vector(const char *what, const void *data, size_t len, const char *want) {
    RsSha256 c;
    uint8_t digest[32];
    char hex[65];
    rs_sha256_init(&c);
    rs_sha256_update(&c, data, len);
    rs_sha256_final(&c, digest);
    rs_sha256_hex(digest, hex);
    if (strcmp(hex, want) != 0) {
        printf("FAIL %s\n  got  %s\n  want %s\n", what, hex, want);
        failures++;
    } else {
        printf("ok   %s\n", what);
    }
}

int main(void) {
    char million[1000000];
    memset(million, 'a', sizeof(million));

    vector("empty", "", 0, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    vector("abc", "abc", 3, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    vector("448-bit", "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56,
           "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    vector("1e6 a", million, sizeof(million), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

    // The same bytes in odd slices (the buffer path) must give the same digest.
    {
        RsSha256 c;
        uint8_t digest[32];
        char hex[65];
        rs_sha256_init(&c);
        size_t off = 0;
        while (off < sizeof(million)) {
            size_t n = off % 13 + 1; // 1..13 bytes, so the 64-byte buffer is crossed mid-slice
            if (n > sizeof(million) - off)
                n = sizeof(million) - off;
            rs_sha256_update(&c, million + off, n);
            off += n;
        }
        rs_sha256_final(&c, digest);
        rs_sha256_hex(digest, hex);
        if (strcmp(hex, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0") != 0) {
            printf("FAIL sliced updates\n  got  %s\n", hex);
            failures++;
        } else {
            printf("ok   sliced updates\n");
        }
    }

    // rs_sha256_file over a real file, read back by sha256sum below.
    {
        char hex[65];
        uint64_t size = 0;
        if (!rs_sha256_file("test.bin", hex, &size)) {
            printf("FAIL rs_sha256_file could not read test.bin\n");
            failures++;
        } else {
            printf("file %s %llu\n", hex, (unsigned long long)size);
        }
        if (!rs_sha256_file("does-not-exist.bin", hex, NULL))
            printf("ok   missing file refused\n");
        else {
            printf("FAIL missing file accepted\n");
            failures++;
        }
    }
    return failures ? 1 : 0;
}
EOF

# test.bin: 3 MiB of a known pattern, so the 16 KiB read loop runs many times.
python3 - "$TMP/test.bin" <<'EOF'
import sys
with open(sys.argv[1], "wb") as f:
    f.write(bytes((i * 37 + 11) % 251 for i in range(3 * 1024 * 1024)))
EOF

# CC when set (CI passes clang-18: the act image has no `cc`), else the host default.
COMPILER="${CC:-cc}"
command -v "$COMPILER" >/dev/null || { echo "check_sha256: no compiler ($COMPILER); pass CC=..." >&2; exit 1; }
"$COMPILER" -O2 -Wall -Wextra -Wno-unused-parameter -DRS_HOST_TEST -I"$ROOT/src" \
    "$ROOT/src/core/sha256.c" "$TMP/main.c" -o "$TMP/test"
set +e
OUT="$(cd "$TMP" && ./test)"
STATUS=$?
set -e
printf '%s\n' "$OUT"
[ "$STATUS" -eq 0 ] || { echo "FAIL sha256 vectors (exit $STATUS)"; exit 1; }
WANT="$(sha256sum "$TMP/test.bin" | cut -d' ' -f1) SIZE=$(stat -c %s "$TMP/test.bin")"
GOT="$(sed -n 's/^file \([0-9a-f]*\) \([0-9]*\)$/\1 SIZE=\2/p' <<<"$OUT")"
[ "$GOT" = "$WANT" ] || { echo "FAIL file digest: got '$GOT', want '$WANT'"; exit 1; }
echo "ok   rs_sha256_file matches sha256sum"
