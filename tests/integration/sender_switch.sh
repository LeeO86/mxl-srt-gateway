#!/usr/bin/env bash
# IS-05 master_enable of a sender: false stops the MXL writing of its flow and the flow goes from the
# disk, true starts it again under the same id. The other flows of the channel, the SRT input and
# readers of the flow go on. IS-05, IS-04, the disk, the status API and the metric always agree, also
# after a restart, a format change and a stop of the channel.
# Usage: tests/integration/sender_switch.sh [gateway]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${1:-$ROOT/build/mxl-srt-gateway}"
VERIFY="$(dirname "$BIN")/mxl-srt-flow-verify"
WORK="$(mktemp -d)"
trap 'rc=$?; if [ "$rc" != 0 ]; then tail -n 40 "$WORK/gw.log" >&2 || true; fi; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/mxl" "$WORK/state"
cat > "$WORK/config.json" <<JSON
{
  "WEB_PORT": 18149, "SRT_PORT_RANGE": "19270-19279", "NMOS_PORT": 13290,
  "MXL_DOMAIN_SCAN_PATH": "$WORK/mxl", "MXL_OUTPUT_DOMAIN_DIR": "$WORK/mxl/out", "STATE_DIR": "$WORK/state",
  "DECODER": "cpu", "ENCODER": "cpu",
  "channels": [
    {"id": "rx1", "label": "RX1", "direction": "ingest",
     "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19270},
     "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"},
     "audio_outputs": [{"channels": 2, "preset": "sequential"}, {"channels": 2, "preset": "sequential"}]},
    {"id": "tx1", "label": "TX1", "direction": "egress",
     "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19271},
     "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"},
     "egress": {"codec": "h264", "bitrate": 2000000, "preset": "ultrafast", "tune": "zerolatency", "audio_preset": "stereo"}},
    {"id": "tx2", "label": "TX2", "direction": "egress",
     "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19272},
     "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"},
     "egress": {"codec": "h264", "bitrate": 2000000, "preset": "ultrafast", "tune": "zerolatency", "audio_preset": "stereo"}}]
}
JSON

python3 - "$BIN" "$VERIFY" "$WORK" <<'PY'
import json, os, signal, subprocess, sys, time, urllib.error, urllib.request
binary, verify, work = sys.argv[1:4]
WEB = "http://127.0.0.1:18149"
NODE = "http://127.0.0.1:13290/x-nmos/node/v1.3"
IS05 = "http://127.0.0.1:13290/x-nmos/connection/v1.2/single/senders"

def req(url, method="GET", body=None, raw=False):
    data = None if body is None else json.dumps(body).encode()
    r = urllib.request.Request(url, data=data, method=method, headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(r, timeout=5) as answer:
        text = answer.read()
    return text.decode() if raw else (json.loads(text) if text else None)

def wait(what, check, seconds=10):
    end, start = time.time() + seconds, time.time()
    while True:
        try:
            value = check()
            last = value
        except (OSError, KeyError, StopIteration, IndexError) as error:
            value, last = None, repr(error)
        if value:
            print(f"{what}: ok after {time.time() - start:.2f} s")
            return
        if time.time() > end:
            sys.exit(f"{what}: failed ({last})")
        time.sleep(0.05)

def start():
    log = open(f"{work}/gw.log", "ab")
    process = subprocess.Popen([binary], env={**os.environ, "SRTGW_CONFIG_FILE": f"{work}/config.json"}, stdout=log, stderr=log)
    wait("start", lambda: len(req(f"{NODE}/senders")) == 3 and "true" in req(f"{WEB}/readyz", raw=True))
    return process

def stop(process, how=signal.SIGTERM):
    process.send_signal(how)
    process.wait(30)

def status(channel="rx1"):
    return next(c for c in req(f"{WEB}/api/v1/status")["channels"] if c["id"] == channel)

def senders():
    return {s["name"]: s for s in status()["senders"]}

def flow(name):
    flows = status()["flows"]
    return flows["video"] if name == "video" else flows["audio"][int(name.split()[1]) - 1]

def on_disk(flow_id):
    return os.path.exists(f"{work}/mxl/out/{flow_id}.mxl-flow/data")

def inode(name):
    return os.stat(f"{work}/mxl/out/{flow(name)}.mxl-flow/data").st_ino

def patch(name, enable):
    body = {"activation": {"mode": "activate_immediate"}}
    if enable is not None:
        body["master_enable"] = enable
    return req(f"{IS05}/{ids[name]}/staged", "PATCH", body)

def agree(staged={}, **expected):
    """Every place says the same about each sender: name -> on. `staged` names what the controller wants of a stopped channel's."""
    metrics = req(f"{WEB}/metrics", raw=True)
    resources = {s["id"]: s for s in req(f"{NODE}/senders")}
    for key, on in expected.items():
        name = key.replace("_", " ")
        seen = {
            "disk": on_disk(flow(name)),
            "active": req(f"{IS05}/{ids[name]}/active")["master_enable"],
            "staged": req(f"{IS05}/{ids[name]}/staged")["master_enable"] == staged.get(name, on) and on,
            "subscription": resources[ids[name]]["subscription"]["active"],
            "status": senders()[name]["enabled"],
            "metric": f'mxl_srt_gateway_sender_enabled{{channel="rx1",sender="{name}"}} {int(on)}\n' in metrics,
        }
        wrong = {k: v for k, v in seen.items() if v != (True if k == "metric" else on)}
        if wrong:
            return False
    ids_there = [f["id"] for f in req(f"{NODE}/flows")]
    return all(flow(k.replace("_", " ")) in ids_there for k in expected) and len(req(f"{NODE}/sources")) == 3

def moves(name="video"):
    """Grains of the flow are written now."""
    return subprocess.run([verify, f"{work}/mxl/out", flow(name), "5"], capture_output=True).returncode == 0

process = start()
source = None
try:
    ids = {name: s["id"] for name, s in senders().items()}
    wait("all on", lambda: agree(video=True, audio_1=True, audio_2=True))
    patch("video", None)
    assert agree(video=True), "an activation without master_enable switched the sender off"

    # An SRT source, and two readers of the video flow.
    source = subprocess.Popen(["ffmpeg", "-loglevel", "error", "-re", "-f", "lavfi", "-i", "testsrc2=size=1280x720:rate=25", "-f", "lavfi",
        "-i", "sine=frequency=1000:sample_rate=48000", "-c:v", "libx264", "-preset", "ultrafast", "-tune", "zerolatency", "-g", "25", "-c:a", "aac",
        "-f", "mpegts", "srt://127.0.0.1:19270?mode=caller&transtype=live"])
    wait("SRT source", lambda: status()["state"] == "running", 20)
    domain = req(f"{IS05}/{ids['video']}/active")["transport_params"][0]["mxl_domain_id"]
    for channel in ("tx1", "tx2"):
        req(f"{WEB}/api/v1/channels/{channel}/route", "POST", {"video_domain": domain, "video_flow": flow("video"), "audio_flow": flow("audio 1")})
        wait(f"{channel} reads", lambda: status(channel)["state"] == "running")

    # Off.
    others = inode("audio 1"), inode("audio 2")
    video = flow("video")
    patch("video", False)
    wait("video off", lambda: agree(video=False, audio_1=True, audio_2=True), 2)
    patch("video", False)
    time.sleep(1.5)
    assert agree(video=False, audio_1=True, audio_2=True), "off twice"
    assert (inode("audio 1"), inode("audio 2")) == others, "the audio flows were made again"
    assert status()["srt"]["connected"] and status()["state"] == "running", status()
    assert "ready\":true" in req(f"{WEB}/readyz", raw=True)
    silent = {c: status(c)["audio_silent_grains"] for c in ("tx1", "tx2")}
    for channel in silent:
        wait(f"{channel} shows no signal", lambda: status(channel)["state"] == "no_signal", 5)
    assert all(status(c)["audio_silent_grains"] == n for c, n in silent.items()), "the audio of the readers has gaps"
    print("SRT input, audio flows and readers go on ok")

    # On: the same flow, within 1 s.
    began = time.time()
    patch("video", True)
    wait("video on, grains written", lambda: on_disk(video) and moves(), 1.5)
    assert flow("video") == video
    wait("all agree", lambda: agree(video=True, audio_1=True, audio_2=True), 1)
    patch("video", True)
    assert agree(video=True)
    for channel in ("tx1", "tx2"):
        wait(f"{channel} reads again", lambda: status(channel)["state"] == "running", 4)

    # Off + restart (clean and killed), with an audio sender.
    patch("audio 2", False)
    wait("audio 2 off", lambda: agree(video=True, audio_1=True, audio_2=False), 2)
    for how in (signal.SIGTERM, signal.SIGKILL):
        stop(process, how)
        process = start()
        wait(f"off after {how.name}", lambda: agree(video=True, audio_1=True, audio_2=False), 3)
    patch("video", False)

    # Another target format while off.
    channel = next(c for c in req(f"{WEB}/api/v1/config")["channels"] if c["id"] == "rx1")
    channel["target"]["rate"] = "50"
    old = flow("video")
    req(f"{WEB}/api/v1/channels/rx1", "PUT", channel)
    wait("format change while off", lambda: flow("video") != old and agree(video=False, audio_1=True, audio_2=False), 5)
    time.sleep(1.5)
    assert agree(video=False, audio_1=True, audio_2=False) and not on_disk(old)
    patch("video", True)
    wait("on in the new format", lambda: agree(video=True) and moves(), 3)

    # A stopped channel writes nothing: its senders say so and cannot be switched on.
    req(f"{WEB}/api/v1/channels/rx1", "PUT", {"enabled": False})
    wanted = {"video": True, "audio 1": True, "audio 2": False}
    wait("channel stopped", lambda: agree(wanted, video=False, audio_1=False, audio_2=False), 5)
    try:
        patch("video", True)
        sys.exit("a sender of a stopped channel was switched on")
    except urllib.error.HTTPError as error:
        assert error.code == 400, error.code
    # But the controller can switch one off: it stays off when the channel starts.
    patch("audio 1", False)
    wait("off while stopped", lambda: agree({**wanted, "audio 1": False}, video=False, audio_1=False, audio_2=False), 2)
    req(f"{WEB}/api/v1/channels/rx1", "PUT", {"enabled": True})
    wait("channel started, audio 1 and 2 off", lambda: agree(video=True, audio_1=False, audio_2=False), 5)
    time.sleep(1)
    assert agree(video=True, audio_1=False, audio_2=False), "the off for a stopped channel is lost"
    patch("audio 1", True)
    wait("audio 1 on", lambda: agree(video=True, audio_1=True, audio_2=False), 2)

    # A scheduled off, with a stop and a start of the channel before its time.
    req(f"{IS05}/{ids['video']}/staged", "PATCH", {"master_enable": False, "activation": {"mode": "activate_scheduled_relative", "requested_time": "5:0"}})
    due = time.time() + 5
    for enabled in (False, True):
        req(f"{WEB}/api/v1/channels/rx1", "PUT", {"enabled": enabled})
        wait(f"active is {enabled}", lambda: req(f"{IS05}/{ids['video']}/active")["master_enable"] is enabled, 2)
    assert time.time() < due and on_disk(flow("video")), "too slow for this test"
    assert req(f"{IS05}/{ids['video']}/staged")["master_enable"] is False, "the scheduled off was overwritten"
    wait("scheduled off", lambda: agree(video=False, audio_1=True, audio_2=False), 8)
    patch("video", True)
    wait("video on again", lambda: agree(video=True, audio_1=True, audio_2=False), 2)

    # The log says who switched.
    events = [json.loads(l) for l in open(f"{work}/gw.log") if '"event":"sender_' in l]
    assert {e["event"] for e in events} == {"sender_enabled", "sender_disabled"} and all(e["client"] == "127.0.0.1" for e in events), events

    # An audio output that is removed and added again starts on.
    channel = next(c for c in req(f"{WEB}/api/v1/config")["channels"] if c["id"] == "rx1")
    req(f"{WEB}/api/v1/channels/rx1", "PUT", {**channel, "audio_outputs": channel["audio_outputs"][:1]})
    wait("audio 2 forgotten", lambda: json.load(open(f"{work}/state/senders.json")) == {"off": {}}, 5)
    req(f"{WEB}/api/v1/channels/rx1", "PUT", channel)
    wait("audio 2 starts on", lambda: agree(video=True, audio_1=True, audio_2=True), 5)

    # A deleted channel is forgotten: a new one with its id starts on.
    req(f"{WEB}/api/v1/channels/rx1", "DELETE")
    wait("forgotten", lambda: json.load(open(f"{work}/state/senders.json")) == {"off": {}}, 5)
    req(f"{WEB}/api/v1/channels", "POST", {**channel, "enabled": True})
    wait("a new channel starts on", lambda: agree(video=True, audio_1=True, audio_2=True), 5)
finally:
    if source:
        source.kill()
    stop(process)
print("sender switch ok")
PY
