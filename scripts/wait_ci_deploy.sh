#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Wait for the CI run of $1 (short sha), then download and deploy its prx.
set -euo pipefail
CRED=$(printf 'protocol=https\nhost=git.lbxmb.fr\n\n' | git credential fill)
AUTH="$(sed -n 's/^username=//p' <<<"$CRED"):$(sed -n 's/^password=//p' <<<"$CRED")"
for i in $(seq 1 90); do
  st=$(curl -sf -u "$AUTH" "https://git.lbxmb.fr/api/v1/repos/interverti/orbiskate/actions/tasks?limit=5" | python3 -c "import json,sys; print(next((t['status'] for t in json.load(sys.stdin)['workflow_runs'] if t['head_sha'].startswith('$1')),'none'))")
  [ "$st" = success ] && break
  [ "$st" = failure ] && { echo CI FAILED; exit 1; }
  sleep 10
done
echo "CI $st"
# After 15 minutes the newest artifact is still the previous commit's: deploying it would test the wrong build.
[ "$st" = success ] || { echo "CI not done for $1, nothing deployed"; exit 1; }
PRX=$(scripts/ci_prx.sh)
make deploy PS4_IP=192.168.1.178 PRX=$PRX 2>&1 | tail -3
