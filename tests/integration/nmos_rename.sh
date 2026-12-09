#!/usr/bin/env bash
# A channel renamed at run time carries its new label to NMOS: the node API shows it at once and
# the registry receives the senders, flows, sources and receivers again with the new label and a
# newer version. Unchanged resources are not registered again.
# Usage: tests/integration/nmos_rename.sh [gateway]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${1:-$ROOT/build/mxl-srt-gateway}"
WORK="$(mktemp -d)"
API=http://127.0.0.1:18140/api/v1
NODE=http://127.0.0.1:13282/x-nmos/node/v1.3
REG_PORT=13290
GW=""
REG=""
trap 'rc=$?; if [ "$rc" != 0 ]; then tail -n 40 "$WORK/gw.log" >&2 || true; tail -n 20 "$WORK/reg.jsonl" >&2 || true; fi; kill $GW $REG 2>/dev/null || true; rm -rf "$WORK"' EXIT

cat > "$WORK/config.json" <<EOF
{
  "WEB_PORT": 18140,
  "LOG_LEVEL": "info",
  "SRT_PORT_RANGE": "19200-19299",
  "MXL_DOMAIN_SCAN_PATH": "$WORK/mxl",
  "MXL_OUTPUT_DOMAIN_DIR": "$WORK/mxl/out",
  "STATE_DIR": "$WORK/state",
  "DECODER": "cpu",
  "ENCODER": "cpu",
  "NMOS_PORT": 13282,
  "NMOS_REGISTRY_ADDRESS": "127.0.0.1",
  "NMOS_REGISTRY_PORT": $REG_PORT,
  "NMOS_QUERY_ADDRESS": "127.0.0.1",
  "NMOS_QUERY_PORT": $REG_PORT,
  "channels": [
    {
      "id": "rx1",
      "label": "Before",
      "direction": "ingest",
      "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19200, "latency_ms": 120},
      "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"}
    },
    {
      "id": "tx1",
      "label": "Out",
      "direction": "egress",
      "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19202, "latency_ms": 120},
      "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"},
      "egress": {"codec": "h264", "bitrate": 2000000, "preset": "ultrafast", "tune": "zerolatency",
                 "audio_tracks": [{"codec": "aac", "layout": "stereo", "channels": [0, 1], "bitrate": 128000, "language": "eng"}]}
    }
  ]
}
EOF

# A registry that accepts every registration and logs it as one JSON line:
# {"type": ..., "id": ..., "label": ..., "version": ...}.
python3 - "$WORK/reg.jsonl" "$REG_PORT" <<'PY' &
import json, sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
log_path, port = sys.argv[1], int(sys.argv[2])
nodes = set()
seen = set()  # ids registered before: an update answers 200, like a real registry

class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"
    def _send(self, code, data=b""):
        self.send_response(code)
        self.send_header("Content-Length", str(len(data)))
        if data:
            self.send_header("Content-Type", "application/json")
        self.end_headers()
        if data:
            self.wfile.write(data)
    def do_GET(self):
        node = self.path.rsplit("/", 1)[-1]
        if "/nodes/" in self.path:
            self._send(200 if node in nodes else 404, b'{}')
        else:
            self._send(200, b"[]")
    def do_POST(self):
        n = int(self.headers.get("Content-Length", "0") or 0)
        body = self.rfile.read(n) if n else b"{}"
        if "/health/" in self.path:
            self._send(200, b"{}")
            return
        try:
            doc = json.loads(body)
            data = doc.get("data", {})
            if doc.get("type") == "node":
                nodes.add(data.get("id"))
            code = 200 if data.get("id") in seen else 201
            seen.add(data.get("id"))
            with open(log_path, "a", encoding="utf-8") as log:
                log.write(json.dumps({"type": doc.get("type"), "id": data.get("id"),
                                      "label": data.get("label"), "version": data.get("version")}) + "\n")
        except ValueError:
            code = 201
        self._send(code, body)
    def do_DELETE(self):
        self._send(204)
    def log_message(self, fmt, *args):
        return

ThreadingHTTPServer(("127.0.0.1", port), Handler).serve_forever()
PY
REG=$!
for _ in $(seq 1 20); do
  curl -sf -o /dev/null "http://127.0.0.1:${REG_PORT}/x-nmos/query/v1.3/nodes" && break
  sleep 0.1
done

mkdir -p "$WORK/mxl" "$WORK/state"
touch "$WORK/reg.jsonl"
SRTGW_CONFIG_FILE="$WORK/config.json" stdbuf -oL -eL "$BIN" > "$WORK/gw.log" 2>&1 &
GW=$!
for _ in $(seq 1 20); do
  curl -fsS http://127.0.0.1:18140/livez 2>/dev/null | grep -q ok && break
  sleep 0.5
done

# Waits until the node API and the registry show every resource of a channel with the expected
# label prefix (the gateway labels its resources "<channel label> video", "... audio ...").
# Args: what, node API kinds (comma-separated), label prefix, seconds.
wait_labels() {
  python3 - "$NODE" "$WORK/reg.jsonl" "$@" <<'PY'
import json, sys, time, urllib.request
node, reg, what, kinds, prefix, seconds = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4].split(","), sys.argv[5], float(sys.argv[6])
deadline = time.time() + seconds
while True:
    problems = []
    registered = {}
    for line in open(reg, encoding="utf-8"):
        doc = json.loads(line)
        registered[doc["id"]] = doc
    for kind in kinds:
        resources = json.load(urllib.request.urlopen(f"{node}/{kind}"))
        mine = [r for r in resources if r["label"].startswith(prefix + " ")]
        if not mine:
            problems.append(f"node API {kind}: none labelled '{prefix} ...' ({[r['label'] for r in resources]})")
        for r in mine:
            seen = registered.get(r["id"])
            if seen is None or seen["label"] != r["label"]:
                problems.append(f"registry {kind} {r['id']}: {seen and seen['label']!r}, node API {r['label']!r}")
            elif seen["version"] != r["version"]:
                problems.append(f"registry {kind} {r['id']}: version {seen['version']}, node API {r['version']}")
    if not problems:
        print(what, "ok")
        break
    if time.time() > deadline:
        print(what, "failed:", *problems, sep="\n  ", file=sys.stderr)
        sys.exit(1)
    time.sleep(0.25)
PY
}

wait_labels "initial labels" senders,flows,sources Before 20
wait_labels "initial receiver labels" receivers Out 20

# Rename both channels while they run.
curl -fsS -X PUT "$API/channels/rx1" -H 'content-type: application/json' -d '{"label": "After"}' >/dev/null
curl -fsS -X PUT "$API/channels/tx1" -H 'content-type: application/json' -d '{"label": "Out renamed"}' >/dev/null
wait_labels "renamed ingest channel" senders,flows,sources After 10
wait_labels "renamed egress channel" receivers "Out renamed" 10

# Nothing is left with an old label.
python3 - "$NODE" <<'PY'
import json, sys, urllib.request
for kind in ("senders", "flows", "sources", "receivers"):
    for r in json.load(urllib.request.urlopen(f"{sys.argv[1]}/{kind}")):
        assert not r["label"].startswith(("Before ", "Out video", "Out audio")), (kind, r["label"])
print("no old labels left")
PY

# Without a change no resource is registered again (the sync runs every 500 ms).
before="$(wc -l < "$WORK/reg.jsonl")"
sleep 3
after="$(wc -l < "$WORK/reg.jsonl")"
[ "$after" = "$before" ] || { echo "$((after - before)) registrations without a change" >&2; exit 1; }
echo "steady: no registration without a change"

kill -TERM "$GW" || true
wait "$GW" || true
GW=""
echo "nmos rename ok"
