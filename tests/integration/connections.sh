#!/usr/bin/env bash
# The export has the connections NMOS has set: the MXL source of every egress and the senders that
# are off. An import sets them only with ?connections=1.
# Usage: tests/integration/connections.sh [gateway]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${1:-$ROOT/build/mxl-srt-gateway}"
WORK="$(mktemp -d)"
trap 'rc=$?; if [ "$rc" != 0 ]; then tail -n 40 "$WORK/gw.log" >&2 || true; fi; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/mxl" "$WORK/state"

cat > "$WORK/config.json" <<JSON
{
  "WEB_PORT": 18151,
  "SRT_PORT_RANGE": "19240-19259",
  "MXL_DOMAIN_SCAN_PATH": "$WORK/mxl",
  "MXL_OUTPUT_DOMAIN_DIR": "$WORK/mxl/out",
  "STATE_DIR": "$WORK/state",
  "DECODER": "cpu",
  "ENCODER": "cpu",
  "NMOS_PORT": 13291,
  "channels": [
    {"id": "rx1", "label": "RX1", "direction": "ingest",
     "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19240},
     "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"}},
    {"id": "rx2", "label": "RX2", "direction": "ingest",
     "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19241},
     "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"}},
    {"id": "tx1", "label": "TX1", "direction": "egress",
     "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19242},
     "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"},
     "egress": {"codec": "h264", "bitrate": 2000000, "preset": "ultrafast", "tune": "zerolatency"}}
  ]
}
JSON

python3 - "$BIN" "$WORK" <<'PY'
import json, os, signal, subprocess, sys, time, urllib.error, urllib.request
binary, work = sys.argv[1], sys.argv[2]
WEB = "http://127.0.0.1:18151"
NODE = "http://127.0.0.1:13291/x-nmos/node/v1.3"
IS05 = "http://127.0.0.1:13291/x-nmos/connection/v1.2/single"

def req(url, method="GET", body=None):
    data = None if body is None else json.dumps(body).encode()
    r = urllib.request.Request(url, data=data, method=method, headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(r, timeout=5) as answer:
        text = answer.read()
    return json.loads(text) if text else None

def wait(what, check, seconds=15):
    end = time.time() + seconds
    while True:
        try:
            value = check()
        except (OSError, KeyError, StopIteration, IndexError) as error:
            value = None
            last = repr(error)
        else:
            last = "not reached"
        if value:
            print(what, "ok")
            return value
        if time.time() > end:
            sys.exit(f"{what}: failed ({last})")
        time.sleep(0.25)

def start():
    log = open(f"{work}/gw.log", "ab")
    process = subprocess.Popen([binary], env={**os.environ, "SRTGW_CONFIG_FILE": f"{work}/config.json"}, stdout=log, stderr=log)
    wait("start", lambda: len(req(f"{NODE}/receivers")) == 2)
    return process

def named(kind, label):
    return next(r for r in req(f"{NODE}/{kind}") if r["label"] == label)

def active(kind, resource):
    return req(f"{IS05}/{kind}/{resource}/active")

def flow(channel):
    return next(c for c in req(f"{WEB}/api/v1/status")["channels"] if c["id"] == channel)["flows"]["video"]

def activate(kind, resource, body):
    req(f"{IS05}/{kind}/{resource}/staged", "PATCH", {**body, "activation": {"mode": "activate_immediate"}})

def export():
    return req(f"{WEB}/api/v1/config/export")

def refused(document):
    try:
        req(f"{WEB}/api/v1/config/import?connections=1", "POST", document)
    except urllib.error.HTTPError as error:
        assert error.code == 400, error.code
        return json.loads(error.read())["error"]
    sys.exit(f"accepted: {document}")

DOMAIN = "5a5a5a5a-0000-4000-8000-000000000001"
VIDEO = "5a5a5a5a-0000-4000-8000-0000000000aa"
AUDIO = "5a5a5a5a-0000-4000-8000-0000000000bb"
SENDER = "5a5a5a5a-0000-4000-8000-0000000000cc"
process = start()
try:
    assert export()["connections"] == {"receivers": {}, "senders_off": {}}, export()["connections"]
    video = named("receivers", "TX1 video")["id"]
    audio = named("receivers", "TX1 audio")["id"]
    activate("receivers", video, {"master_enable": True, "sender_id": SENDER, "transport_params": [{"mxl_domain_id": DOMAIN, "mxl_flow_id": VIDEO}]})
    activate("receivers", audio, {"master_enable": True, "transport_params": [{"mxl_domain_id": DOMAIN, "mxl_flow_id": AUDIO}]})
    activate("senders", named("senders", "RX1 video")["id"], {"master_enable": False})
    saved = export()
    assert saved["connections"] == {
        "receivers": {"tx1": {"video": {"active": True, "domain_id": DOMAIN, "flow_id": VIDEO, "sender_id": SENDER},
                              "audio": {"active": True, "domain_id": DOMAIN, "flow_id": AUDIO, "sender_id": ""}}},
        "senders_off": {"rx1": ["video"]}}, saved["connections"]
    assert "connections" not in req(f"{WEB}/api/v1/config")
    print("export has the connections ok")

    # Everything changed since.
    activate("receivers", video, {"master_enable": True, "sender_id": None, "transport_params": [{"mxl_domain_id": DOMAIN, "mxl_flow_id": AUDIO}]})
    activate("receivers", audio, {"master_enable": False})
    activate("senders", named("senders", "RX1 video")["id"], {"master_enable": True})
    activate("senders", named("senders", "RX2 audio")["id"], {"master_enable": False})
    changed = export()["connections"]
    assert changed["senders_off"] == {"rx2": ["audio 1"]}, changed

    req(f"{WEB}/api/v1/config/import", "POST", saved)
    assert export()["connections"] == changed, export()["connections"]
    assert "connections" not in json.load(open(f"{work}/config.json")), "connections in the saved file"
    # Only the whole parameter counts.
    req(f"{WEB}/api/v1/config/import?connections=10", "POST", saved)
    assert export()["connections"] == changed, export()["connections"]
    print("import leaves the connections alone ok")

    # A wrong document changes nothing, also not its settings.
    for wrong in ({}, {"receivers": {}}, {"receivers": [], "senders_off": {}}, {"receivers": {"tx1": 1}, "senders_off": {}},
                  {"receivers": {"tx1": {"video": {"active": "yes"}}}, "senders_off": {}},
                  {"receivers": {"tx1": {"video": {"active": True, "flow_id": 5}}}, "senders_off": {}},
                  {"receivers": {}, "senders_off": {"rx1": "video"}}, {"receivers": {}, "senders_off": {"rx1": ["sound"]}}):
        refused({"connections": wrong, "channels": []})
    refused({"channels": []})
    assert export()["connections"] == changed and len(export()["channels"]) == 3
    print("wrong connections refused ok")

    req(f"{WEB}/api/v1/config/import?connections=1", "POST", saved)
    assert export()["connections"] == saved["connections"], export()["connections"]
    wait("IS-05 shows the imported connections", lambda: active("receivers", video)["transport_params"][0]["mxl_flow_id"] == VIDEO
         and active("receivers", video)["sender_id"] == SENDER and active("receivers", audio)["master_enable"] is True
         and active("senders", named("senders", "RX1 video")["id"])["master_enable"] is False
         and active("senders", named("senders", "RX2 audio")["id"])["master_enable"] is True)

    # Not in the document: disconnected, the sender on.
    req(f"{WEB}/api/v1/config/import?connections=1", "POST", {**saved, "connections": {"receivers": {}, "senders_off": {}}})
    wait("a receiver that is not in the document is disconnected", lambda: active("receivers", video)["master_enable"] is False
         and active("receivers", audio)["master_enable"] is False and active("senders", named("senders", "RX1 video")["id"])["master_enable"] is True)

    # The document also sets up an empty gateway, and it lasts.
    req(f"{WEB}/api/v1/config/import", "POST", {"channels": []})
    assert export()["connections"] == {"receivers": {}, "senders_off": {}}, export()["connections"]
    req(f"{WEB}/api/v1/config/import?connections=1", "POST", saved)
    process.send_signal(signal.SIGTERM)
    assert process.wait(15) == 143, process.returncode
    process = start()
    wait("restored and kept over a restart", lambda: export()["connections"] == saved["connections"])
finally:
    process.kill()
    process.wait()
PY
echo "connections ok"
