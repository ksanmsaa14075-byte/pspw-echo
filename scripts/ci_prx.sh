#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Download the newest orbiskate-1.29 CI artifact into DIR (default build/ci) and print the .prx path.
# Credentials come from git's own credential store for git.lbxmb.fr (nothing is written anywhere).
set -euo pipefail
DIR=${1:-build/ci}
API=https://git.lbxmb.fr/api/v1/repos/interverti/orbiskate/actions/artifacts
CRED=$(printf 'protocol=https\nhost=git.lbxmb.fr\n\n' | git credential fill)
AUTH="$(sed -n 's/^username=//p' <<<"$CRED"):$(sed -n 's/^password=//p' <<<"$CRED")"
URL=$(curl -sf -u "$AUTH" "$API?name=orbiskate-1.29" | python3 -c 'import json,sys; a=[x for x in json.load(sys.stdin) if x["name"]=="orbiskate-1.29" and not x["expired"]]; print(max(a, key=lambda x: x["id"])["archive_download_url"])')
mkdir -p "$DIR"
curl -sfL -u "$AUTH" -o "$DIR/artifact.zip" "$URL"
unzip -o -q "$DIR/artifact.zip" -d "$DIR"
find "$DIR" -name 'orbiskate.prx' -print -quit
