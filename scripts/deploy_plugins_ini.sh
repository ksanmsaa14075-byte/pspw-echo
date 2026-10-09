#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Usage: deploy_plugins_ini.sh <ps4_ip> <title_id> <prx_path>
# Back up /data/GoldHEN/plugins.ini (plugins.ini.bak, kept if it already exists), then add the plugin under [title_id].
set -euo pipefail
IP=$1 TID=$2 PRX=$3
URL=ftp://$IP:2121/data/GoldHEN
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT

curl -sS "$URL/plugins.ini" -o "$TMP/plugins.ini" 2>/dev/null || : > "$TMP/plugins.ini"
if ! curl -sSI "$URL/plugins.ini.bak" >/dev/null 2>&1; then
    curl -sS -T "$TMP/plugins.ini" "$URL/plugins.ini.bak"
    echo "backup: plugins.ini.bak"
fi
if grep -qxF "$PRX" "$TMP/plugins.ini"; then
    echo "plugins.ini already lists $PRX"; exit 0
fi
if grep -qxF "[$TID]" "$TMP/plugins.ini"; then
    sed -i "/^\[$TID\]\r\?$/a $PRX" "$TMP/plugins.ini"
else
    printf '\n[%s]\n%s\n' "$TID" "$PRX" >> "$TMP/plugins.ini"
fi
curl -sS -T "$TMP/plugins.ini" "$URL/plugins.ini"
echo "plugins.ini updated:"; cat "$TMP/plugins.ini"
