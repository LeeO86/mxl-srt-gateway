#!/usr/bin/env bash
# The node API and IS-05 show what the gateway does: a sender follows its flow when the target
# format changes, a deleted channel's resources go, an activation with "auto" keeps a sender's flow
# id, and a receiver shows the route the egress reads, also after a restart and after a change
# through the REST API.
# Usage: tests/integration/nmos_state.sh [gateway]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${1:-$ROOT/build/mxl-srt-gateway}"
WORK="$(mktemp -d)"
trap 'rc=$?; if [ "$rc" != 0 ]; then tail -n 40 "$WORK/gw.log" >&2 || true; fi; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/mxl" "$WORK/state"

cat > "$WORK/config.json" <<JSON
{
  "WEB_PORT": 18145,
  "SRT_PORT_RANGE": "19220-19239",
  "MXL_DOMAIN_SCAN_PATH": "$WORK/mxl",
  "MXL_OUTPUT_DOMAIN_DIR": "$WORK/mxl/out",
  "STATE_DIR": "$WORK/state",
  "DECODER": "cpu",
  "ENCODER": "cpu",
  "NMOS_PORT": 13285,
  "channels": [
    {"id": "rx1", "label": "RX1", "direction": "ingest",
     "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19220},
     "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"}},
    {"id": "rx2", "label": "RX2", "direction": "ingest",
     "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19221},
     "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"}},
    {"id": "tx1", "label": "TX1", "direction": "egress",
     "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19222},
     "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"},
     "egress": {"codec": "h264", "bitrate": 2000000, "preset": "ultrafast", "tune": "zerolatency"}}
  ]
}
JSON

python3 - "$BIN" "$WORK" <<'PY'
import json, os, signal, subprocess, sys, time, urllib.request
binary, work = sys.argv[1], sys.argv[2]
WEB = "http://127.0.0.1:18145"
NODE = "http://127.0.0.1:13285/x-nmos/node/v1.3"
IS05 = "http://127.0.0.1:13285/x-nmos/connection/v1.2/single"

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

process = start()
try:
    sender = named("senders", "RX1 video")
    domain = active("senders", sender["id"])["transport_params"][0]["mxl_domain_id"]
    assert sender["subscription"]["active"] is True and active("senders", sender["id"])["master_enable"] is True, sender

    # null and "auto" are the sender's own domain and flow.
    for value, enable in ((None, False), (None, True), ("auto", False), ("auto", True)):
        activate("senders", sender["id"], {"master_enable": enable, "transport_params": [{"mxl_domain_id": value, "mxl_flow_id": value}]})
        now = active("senders", sender["id"])
        assert now["master_enable"] is enable and now["transport_params"] == [{"mxl_domain_id": domain, "mxl_flow_id": flow("rx1")}], (value, enable, now)
    print("sender activated with null and auto ok")

    # Another target format is another flow.
    old = flow("rx1")
    channel = next(c for c in req(f"{WEB}/api/v1/config")["channels"] if c["id"] == "rx1")
    channel["target"]["rate"] = "50"
    req(f"{WEB}/api/v1/channels/rx1", "PUT", channel)
    wait("sender follows its flow", lambda: flow("rx1") != old and named("senders", "RX1 video")["flow_id"] == flow("rx1")
         and active("senders", sender["id"])["transport_params"][0]["mxl_flow_id"] == flow("rx1")
         and old not in [f["id"] for f in req(f"{NODE}/flows")])

    req(f"{WEB}/api/v1/channels/rx2", "DELETE")
    wait("a deleted channel's resources go", lambda: not any(
        r["label"].startswith("RX2") for kind in ("senders", "flows", "sources") for r in req(f"{NODE}/{kind}"))
        and len(req(f"{IS05}/senders/")) == 2 and len(req(f"{NODE}/devices")[0]["senders"]) == 2)

    # A receiver after a restart.
    receiver = named("receivers", "TX1 video")["id"]
    activate("receivers", receiver, {"master_enable": True, "sender_id": sender["id"],
                                     "transport_params": [{"mxl_domain_id": domain, "mxl_flow_id": flow("rx1")}]})
    before = active("receivers", receiver)
    process.send_signal(signal.SIGTERM)
    process.wait(30)
    process = start()
    def restored():
        now = active("receivers", receiver)
        return (now["master_enable"], now["sender_id"], now["transport_params"]) == (True, sender["id"], before["transport_params"]) \
            and named("receivers", "TX1 video")["subscription"] == {"active": True, "sender_id": sender["id"]}
    wait("the receiver shows its saved route", restored)

    # A route set through the REST API.
    req(f"{WEB}/api/v1/channels/tx1/route", "POST", {"video_active": True, "video_domain": domain, "video_flow": old})
    wait("the receiver shows a route of the REST API", lambda: active("receivers", receiver)["transport_params"][0]["mxl_flow_id"] == old
         and named("receivers", "TX1 video")["subscription"] == {"active": True, "sender_id": None})
finally:
    process.send_signal(signal.SIGTERM)
    process.wait(30)
print("nmos state ok")
PY
