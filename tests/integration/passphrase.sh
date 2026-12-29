#!/usr/bin/env bash
# SRT ignores a passphrase that has not 10 to 80 bytes. A channel with internet exposure and such a
# passphrase from an older configuration does not start, the others run (one of them with a warning).
# A new one is refused, by the API and by an import.
# Usage: tests/integration/passphrase.sh [gateway]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${1:-$ROOT/build/mxl-srt-gateway}"
WORK="$(mktemp -d)"
trap 'rc=$?; if [ "$rc" != 0 ]; then tail -n 40 "$WORK/gw.log" >&2 || true; fi; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/mxl" "$WORK/state"
cat > "$WORK/config.json" <<JSON
{
  "WEB_PORT": 18152, "SRT_PORT_RANGE": "19280-19289", "NMOS_PORT": 13293,
  "MXL_DOMAIN_SCAN_PATH": "$WORK/mxl", "MXL_OUTPUT_DOMAIN_DIR": "$WORK/mxl/out", "STATE_DIR": "$WORK/state",
  "DECODER": "cpu", "ENCODER": "cpu",
  "channels": [
    {"id": "net", "label": "Net", "direction": "ingest",
     "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19280, "passphrase": "net-shrt",
             "exposure": "internet", "accepted_streamids": ["a"]},
     "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"}},
    {"id": "old", "label": "Old", "direction": "ingest",
     "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19281, "passphrase": "old-shrt"},
     "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"}},
    {"id": "good", "label": "Good", "direction": "ingest",
     "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19282, "passphrase": "long-enough-1"},
     "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"}}]
}
JSON

python3 - "$BIN" "$WORK" <<'PY'
import json, os, signal, socket, subprocess, sys, time, urllib.error, urllib.request
binary, work = sys.argv[1:3]
WEB = "http://127.0.0.1:18152"

def req(path, method="GET", body=None):
    data = None if body is None else json.dumps(body).encode()
    r = urllib.request.Request(WEB + path, data=data, method=method, headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(r, timeout=5) as answer:
        text = answer.read().decode()
    return json.loads(text) if text.startswith(("{", "[")) else text

def refused(path, method, body):
    before = req("/api/v1/config/export?secrets=1")
    try:
        req(path, method, body)
    except urllib.error.HTTPError as error:
        assert error.code == 400, error.code
        assert req("/api/v1/config/export?secrets=1") == before, "a refused change changed something"
        reason = json.loads(error.read())["error"]
        assert "10 to 80 bytes" in reason and "shrt" not in reason, reason
        return reason
    sys.exit(f"accepted: {method} {path}")

def wait(what, check, seconds=10):
    end = time.time() + seconds
    while True:
        try:
            if check():
                print(what, "ok")
                return
        except OSError:
            pass
        if time.time() > end:
            sys.exit(f"{what}: failed")
        time.sleep(0.1)

def channels():
    return {c["id"]: c for c in req("/api/v1/status")["channels"]}

def written(name):
    return os.path.exists(f"{work}/mxl/out/{channels()[name]['flows']['video']}.mxl-flow/data")

def port_free(port):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        try:
            s.bind(("127.0.0.1", port))
            return True
        except OSError:
            return False

def start():
    log = open(f"{work}/gw.log", "wb")
    process = subprocess.Popen([binary], env={**os.environ, "SRTGW_CONFIG_FILE": f"{work}/config.json"}, stdout=log, stderr=log)
    wait("start", lambda: req("/readyz")["ready"])
    return process

process = start()
try:
    # Both old values are kept; only the internet channel does not run.
    wait("the other channels run", lambda: written("old") and written("good") and not port_free(19281) and not port_free(19282))
    time.sleep(1)
    now = channels()
    assert now["net"]["state"] == "error" and "10 to 80 bytes" in now["net"]["error"], now["net"]
    assert port_free(19280) and not written("net"), "the internet channel runs"
    assert not now["old"]["error"] and now["old"]["passphrase_length_wrong"] and not now["good"]["passphrase_length_wrong"], now
    assert 'mxl_srt_gateway_channel_state{channel="net"' in req("/metrics")
    log = open(f"{work}/gw.log").read()
    assert log.count('"event":"channel_not_started"') == 1 and log.count('"event":"srt_passphrase_length"') == 1 and "shrt" not in log, log
    print("internet channel not started, the others run ok")

    assert "good (Good)" in refused("/api/v1/channels/good", "PUT", {"srt": {"passphrase": "new-shrt"}})
    refused("/api/v1/channels", "POST", {"id": "new", "srt": {"passphrase": "new-shrt"}})
    req("/api/v1/channels/old", "PUT", {"label": "Renamed"})
    assert channels()["old"]["label"] == "Renamed"
    print("new value refused, old channel edited ok")

    # A backup from here goes in again here, but not into a gateway without these channels.
    backup = req("/api/v1/config/export?secrets=1")
    req("/api/v1/config/import", "POST", backup)
    req("/api/v1/channels/net", "DELETE")
    req("/api/v1/channels/old", "DELETE")
    for query in ("", "?connections=1"):
        reason = refused("/api/v1/config/import" + query, "POST", backup)
        assert "net (Net), old (Renamed)" in reason and "good" not in reason, reason
    assert list(channels()) == ["good"] and channels()["good"]["state"] != "error"
    print("import refused with the names ok")

    # A longer passphrase starts the channel.
    for channel in backup["channels"]:
        if channel["id"] == "net":
            channel["srt"]["passphrase"] = "long-enough-2"
            req("/api/v1/channels", "POST", channel)
    wait("the repaired channel runs", lambda: channels()["net"]["state"] != "error" and written("net") and not port_free(19280))
finally:
    process.send_signal(signal.SIGTERM)
    code = process.wait(30)
assert code == 143, code
print("passphrase ok")
PY
