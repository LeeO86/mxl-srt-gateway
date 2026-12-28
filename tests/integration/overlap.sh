#!/usr/bin/env bash
# Two gateways with the same settings overlap for a moment (a pod and its replacement), both with
# MXL_CLEANUP_ON_EXIT=true. The one that stops, or that cannot start because a port is in use
# (exit 75), must leave the domain and the flows of the other one alone; the last one removes them.
# An own domain that is gone while no flow is written comes back.
# Usage: tests/integration/overlap.sh [gateway]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${1:-$ROOT/build/mxl-srt-gateway}"
WORK="$(mktemp -d)"
OUT="$WORK/mxl/own"
A=""
B=""
trap 'rc=$?; if [ "$rc" != 0 ]; then tail -n 20 "$WORK"/*.log >&2 || true; fi; kill $A $B 2>/dev/null || true; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/mxl"

# start NAME WEB_PORT NMOS_PORT SRT_PORT ENABLED: a gateway with one ingest; its pid is in PID.
start() {
  mkdir -p "$WORK/state-$1"
  cat > "$WORK/$1.json" <<EOF2
{"WEB_PORT": $2, "NMOS_PORT": $3, "SRT_PORT_RANGE": "$4-$4", "NMOS_SEED": "overlap-test",
 "MXL_DOMAIN_SCAN_PATH": "$WORK/mxl", "MXL_OUTPUT_DOMAIN_DIR": "$OUT", "MXL_CLEANUP_ON_EXIT": true,
 "STATE_DIR": "$WORK/state-$1", "DECODER": "cpu", "ENCODER": "cpu",
 "channels": [{"id": "rx1", "label": "RX1", "direction": "ingest", "enabled": $5,
   "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": $4},
   "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"}}]}
EOF2
  SRTGW_CONFIG_FILE="$WORK/$1.json" "$BIN" > "$WORK/$1.log" 2>&1 &
  PID=$!
}
wait_ready() {
  for _ in $(seq 1 60); do
    curl -fsS "http://127.0.0.1:$1/readyz" >/dev/null 2>&1 && return 0
    sleep 0.25
  done
  echo "gateway on port $1 is not ready" >&2
  return 1
}
# expect_exit PID CODE NAME
expect_exit() {
  local code=0
  for _ in $(seq 1 60); do
    kill -0 "$1" 2>/dev/null || break
    sleep 0.25
  done
  if kill -0 "$1" 2>/dev/null; then
    kill -KILL "$1"
    echo "$3: still running after 15 s" >&2
    return 1
  fi
  wait "$1" || code=$?
  [ "$code" = "$2" ] || { echo "$3: exit $code, not $2" >&2; return 1; }
}
# Names and inodes of the domain's files.
files() { stat -c '%n %i' "$OUT/domain_def.json" "$OUT"/*.mxl-flow/data; }
same_files() {
  [ "$(files 2>/dev/null)" = "$before" ] || { echo "$1: the files of the running gateway changed" >&2; ls -lR "$OUT" >&2 || true; return 1; }
  echo "$1: domain and flows unchanged"
}

start a 18190 13290 19701 true
A=$PID
wait_ready 18190
before="$(files)"

start b 18191 13292 19702 true
B=$PID
wait_ready 18191
kill -TERM "$B"
expect_exit "$B" 143 "second gateway"
B=""
sleep 1
same_files "second gateway stopped"

# The web port of the first one: exit 75 after the channels started.
start c 18190 13294 19703 true
expect_exit "$PID" 75 "web port in use"
sleep 1
same_files "web port in use"

# The same for the NMOS port.
start c 18192 13290 19703 true
expect_exit "$PID" 75 "NMOS port in use"
sleep 1
same_files "NMOS port in use"

kill -TERM "$A"
expect_exit "$A" 143 "first gateway"
A=""
[ ! -e "$OUT" ] || { echo "the last gateway did not remove its domain" >&2; exit 1; }
echo "last gateway stopped: domain removed"

# Without a flow nobody can see that the domain is in use: made again, also for the next flow.
start d 18190 13290 19701 false
A=$PID
wait_ready 18190
start e 18191 13292 19702 false
B=$PID
wait_ready 18191
kill -TERM "$B"
expect_exit "$B" 143 "second gateway without a flow"
B=""
sleep 1.5
[ -s "$OUT/domain_def.json" ] || { echo "the domain did not come back" >&2; exit 1; }
curl -fsS -X PUT http://127.0.0.1:18190/api/v1/channels/rx1 -H 'content-type: application/json' -d '{"enabled": true}' >/dev/null
sleep 3
files >/dev/null || { echo "no flow in the domain that came back" >&2; exit 1; }
echo "without a flow: the domain came back"
kill -TERM "$A"
expect_exit "$A" 143 "gateway"
A=""
echo "overlap ok"
