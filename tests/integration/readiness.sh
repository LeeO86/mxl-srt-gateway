#!/usr/bin/env bash
# /readyz: 503 with a reason until the node was registered once, 200 without any SRT peer or input
# flow, and still 200 when the registry is lost later (the body and a metric say so).
# Usage: tests/integration/readiness.sh [gateway]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${1:-$ROOT/build/mxl-srt-gateway}"
WORK="$(mktemp -d)"
WEB=http://127.0.0.1:18146
REG_PORT=13296
GW=""
REG=""
trap 'rc=$?; if [ "$rc" != 0 ]; then tail -n 40 "$WORK/gw.log" >&2 || true; fi; kill $GW $REG 2>/dev/null || true; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/mxl" "$WORK/state"

cat > "$WORK/config.json" <<EOF2
{
  "WEB_PORT": 18146, "SRT_PORT_RANGE": "19240-19249",
  "MXL_DOMAIN_SCAN_PATH": "$WORK/mxl", "MXL_OUTPUT_DOMAIN_DIR": "$WORK/mxl/out", "STATE_DIR": "$WORK/state",
  "DECODER": "cpu", "ENCODER": "cpu",
  "NMOS_PORT": 13286, "NMOS_REGISTRY_ADDRESS": "127.0.0.1", "NMOS_REGISTRY_PORT": $REG_PORT,
  "NMOS_QUERY_ADDRESS": "127.0.0.1", "NMOS_QUERY_PORT": $REG_PORT,
  "channels": [{"id": "rx1", "label": "RX1", "direction": "ingest",
    "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19240},
    "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"}}]
}
EOF2

# Waits until /readyz answers with the code and its body has the text.
wait_ready() {
  local answer=""
  for _ in $(seq 1 60); do
    answer="$(curl -s -m 3 -w ' %{http_code}' "$WEB/readyz" || true)"
    case "$answer" in *"$2"*" $1") echo "$3: $1 ok"; return 0 ;; esac
    sleep 0.25
  done
  echo "$3: expected $1 with $2, got: $answer" >&2
  return 1
}
metric() { curl -fsS "$WEB/metrics" | grep -qx "$1" || { echo "no metric '$1'" >&2; return 1; }; }

SRTGW_CONFIG_FILE="$WORK/config.json" "$BIN" > "$WORK/gw.log" 2>&1 &
GW=$!
wait_ready 503 '"reason":"not registered' "no registry yet"
curl -fsS "$WEB/livez" >/dev/null
metric 'mxl_srt_gateway_nmos_registered 0'

# A registry that lists every node.
python3 - "$REG_PORT" <<'PY' &
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer
class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Length", "2")
        self.end_headers()
        self.wfile.write(b"{}")
    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length", "0") or 0))
        self.send_response(201)
        self.send_header("Content-Length", "0")
        self.end_headers()
    def log_message(self, *args):
        return
HTTPServer(("127.0.0.1", int(sys.argv[1])), Handler).serve_forever()
PY
REG=$!
wait_ready 200 '"nmos_registered":true' "registered"
metric 'mxl_srt_gateway_nmos_registered 1'

kill "$REG"
wait "$REG" 2>/dev/null || true
REG=""
wait_ready 200 '"nmos_registered":false' "registry lost"
metric 'mxl_srt_gateway_nmos_registered 0'

# The timing check says the same in both places.
trusted=0
curl -fsS "$WEB/readyz" | grep -q '"timing_trusted":true' && trusted=1
metric "mxl_srt_gateway_timing_trusted $trusted"
echo "readiness ok"
