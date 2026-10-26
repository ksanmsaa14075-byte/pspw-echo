#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Prints the plugin version from src/core/version.h, and refuses a tag that does not match it:
# the release workflow runs this before building anything, so a mistyped tag publishes nothing.
#   scripts/release/check_version.sh v0.1.0   -> prints 0.1.0
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
TAG="${1:-}"

VERSION="$(sed -n 's/^#define RS_VERSION "\([^"]*\)"$/\1/p' "$ROOT/src/core/version.h")"
if [ -z "$VERSION" ]; then
    echo "check_version: no RS_VERSION in src/core/version.h" >&2
    exit 1
fi
if [ -n "$TAG" ] && [ "$TAG" != "v$VERSION" ]; then
    echo "check_version: tag $TAG does not match RS_VERSION $VERSION (expected v$VERSION)" >&2
    exit 1
fi
echo "$VERSION"
