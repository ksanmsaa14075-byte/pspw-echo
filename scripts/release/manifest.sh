#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Writes the plugin's update manifest (the updates.txt asset of the `update` release of interverti/orbiskate) on stdout.
# The plugin reads it at start (src/features/update/update.c): one `key=value` per line, nothing else to parse.
#   scripts/release/manifest.sh <version> <game> <prx-file> <prx-url> [notes...]
set -euo pipefail

VERSION="${1:?usage: manifest.sh <version> <game> <prx-file> <prx-url> [notes...]}"
GAME="${2:?}"
PRX="${3:?}"
URL="${4:?}"
shift 4
NOTES="${*:-OrbiSkate $VERSION}"
NOTES="${NOTES//$'\n'/ }" # one line: the plugin reads a line per key

[ -f "$PRX" ] || { echo "manifest: $PRX not found" >&2; exit 1; }

printf '# OrbiSkate update manifest, written by .forgejo/workflows/release.yml on a v* tag. Do not edit by hand.\n'
printf 'version=%s\n' "$VERSION"
printf 'game=%s\n' "$GAME"
printf 'prx=%s\n' "$URL"
printf 'sha256=%s\n' "$(sha256sum "$PRX" | cut -d' ' -f1)"
printf 'size=%s\n' "$(stat -c %s "$PRX")"
printf 'date=%s\n' "$(date -u +%Y-%m-%d)"
printf 'notes=%s\n' "$NOTES"
