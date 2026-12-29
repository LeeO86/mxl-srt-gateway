#!/usr/bin/env bash
# A wrong setting ends the start with exit 78 and names the setting. An output directory of another
# domain does the same, and nothing is written there.
# Usage: tests/integration/start_errors.sh [gateway]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${1:-$ROOT/build/mxl-srt-gateway}"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/mxl/other" "$WORK/state"
OTHER=11111111-2222-4333-8444-555555555555
OWN=99999999-2222-4333-8444-555555555555
echo "{\"id\":\"$OTHER\",\"label\":\"other\"}" > "$WORK/mxl/other/domain_def.json"

# The gateway must end with this code and this text in the log.
start() {
  local code="$1" text="$2" rc=0
  shift 2
  timeout 10 env WEB_PORT=18147 NMOS_PORT=13287 MXL_DOMAIN_SCAN_PATH="$WORK/mxl" STATE_DIR="$WORK/state" "$@" "$BIN" > "$WORK/log" 2>&1 || rc=$?
  if [ "$rc" != "$code" ] || ! grep -q "$text" "$WORK/log"; then
    echo "$*: exit $rc, expected $code with '$text'" >&2
    cat "$WORK/log" >&2
    exit 1
  fi
  echo "$*: exit $rc ok"
}
OUT="MXL_OUTPUT_DOMAIN_DIR=$WORK/mxl/out"
start 78 MXL_CLEANUP_ON_EXIT "$OUT" MXL_CLEANUP_ON_EXIT=ture
start 78 NMOS_DNS_SD "$OUT" NMOS_DNS_SD=enabled
start 78 LOG_LEVEL "$OUT" LOG_LEVEL=verbose
start 78 "MXL_HISTORY_DURATION_NS and MXL_HISTORY_DURATION_MS" "$OUT" MXL_HISTORY_DURATION_NS=200000000 MXL_HISTORY_DURATION_MS=1000
start 78 "belongs to another domain.*$OTHER" "MXL_OUTPUT_DOMAIN_DIR=$WORK/mxl/other" MXL_OUTPUT_DOMAIN_ID=$OWN MXL_CLEANUP_ON_EXIT=true
# Without a configured id it cannot start either, as before.
start 75 "refusing to overwrite" "MXL_OUTPUT_DOMAIN_DIR=$WORK/mxl/other" MXL_CLEANUP_ON_EXIT=true
start 78 MXL_HISTORY_DURATION_MS "$OUT" MXL_HISTORY_DURATION_MS=1000.5
[ "$(ls "$WORK/mxl/other")" = domain_def.json ] && grep -q "$OTHER" "$WORK/mxl/other/domain_def.json"
[ ! -e "$WORK/mxl/out" ]
echo "start errors ok"
