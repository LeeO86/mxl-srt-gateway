#!/usr/bin/env bash
# An egress over a link that takes less than half of its stream: `overhead` limits the
# retransmissions (without a limit it sends about 18 times the stream here), and the egress's status
# and metrics show the loss and the sender's buffer. SRT measures the retransmissions over a second
# and lets short bursts through, so the test allows 4 times the stream.
# Usage: tests/integration/srt_limits.sh [gateway]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${1:-$ROOT/build/mxl-srt-gateway}"
WORK="$(mktemp -d)"
trap 'rc=$?; if [ "$rc" != 0 ]; then tail -n 40 "$WORK/gw.log" >&2 || true; fi; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/mxl" "$WORK/state"
# tx sends its slate at a constant rate; rx gets it through the relay below (19311).
cat > "$WORK/config.json" <<JSON
{
  "WEB_PORT": 18154, "SRT_PORT_RANGE": "19310-19319", "NMOS_PORT": 13296,
  "MXL_DOMAIN_SCAN_PATH": "$WORK/mxl", "MXL_OUTPUT_DOMAIN_DIR": "$WORK/mxl/out", "STATE_DIR": "$WORK/state",
  "DECODER": "cpu", "ENCODER": "cpu",
  "channels": [
    {"id": "tx", "label": "TX", "direction": "egress",
     "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19310, "latency_ms": 500},
     "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"},
     "egress": {"codec": "h264", "bitrate": 5000000, "preset": "ultrafast", "tune": "zerolatency", "audio_preset": "stereo"}},
    {"id": "rx", "label": "RX", "direction": "ingest",
     "srt": {"mode": "caller", "remote_host": "127.0.0.1", "remote_port": 19311, "latency_ms": 500},
     "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"}}]
}
JSON

python3 - "$BIN" "$WORK" <<'PY'
import json, os, signal, socket, subprocess, sys, threading, time, urllib.request
binary, work = sys.argv[1:3]
WEB = "http://127.0.0.1:18154"
sent = 0     # bytes the egress put on the link
limit = None # what the link takes, bytes/s

def relay():
    global sent
    a = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    a.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4 << 20)
    a.bind(("127.0.0.1", 19311))
    b = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    b.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4 << 20)
    b.bind(("127.0.0.1", 0))
    peer = [None]
    def back():
        while True:
            data, peer[0] = a.recvfrom(2048)
            b.sendto(data, ("127.0.0.1", 19310))
    threading.Thread(target=back, daemon=True).start()
    tokens, last = 0.0, time.monotonic()
    while True:
        try:
            data = b.recv(2048)
        except ConnectionError: # nothing listens there yet
            continue
        sent += len(data)
        now = time.monotonic()
        if limit:
            tokens = min(limit * 0.05, tokens + (now - last) * limit)
        last = now
        if limit and tokens < len(data):
            continue
        tokens -= len(data) if limit else 0
        a.sendto(data, peer[0])

def rate(seconds):
    start, t = sent, time.monotonic()
    time.sleep(seconds)
    return (sent - start) / (time.monotonic() - t)

def status(channel):
    return json.load(urllib.request.urlopen(f"{WEB}/api/v1/channels/{channel}/status", timeout=5))

threading.Thread(target=relay, daemon=True).start()
gw = subprocess.Popen([binary], env={**os.environ, "SRTGW_CONFIG_FILE": work + "/config.json"}, stdout=open(work + "/gw.log", "w"), stderr=subprocess.STDOUT)
try:
    for _ in range(60):
        time.sleep(0.5)
        try:
            if status("rx")["state"] == "running":
                break
        except OSError:
            pass
    else:
        sys.exit("rx does not run")
    time.sleep(2)
    stream = rate(4)
    before = status("tx")["srt"]
    limit = stream * 0.4
    time.sleep(3)
    limited = rate(6)
    srt = status("tx")["srt"]
    buffer = max(status("tx")["srt"]["buffer_ms"] for _ in range(100))
    print(f"stream {stream * 8 / 1e6:.1f} Mbit/s, on a link for {limit * 8 / 1e6:.1f} Mbit/s it sends {limited * 8 / 1e6:.1f} Mbit/s; "
          f"loss {srt['loss']}, retrans {srt['retrans']}, drop {srt['drop']}, buffer up to {buffer:.0f} ms")
    assert stream * 8 > 3e6, "no stream"
    assert limited < stream * 4, "retransmissions are not limited"
    assert srt["retrans"] > before["retrans"], "no retransmissions"
    assert srt["loss"] > before["loss"], "the egress shows no loss"
    assert buffer > 0, "the egress shows no buffer"
    metrics = urllib.request.urlopen(WEB + "/metrics", timeout=5).read().decode()
    loss = [line for line in metrics.splitlines() if line.startswith("mxl_srt_gateway_srt_pkt_loss_total") and 'channel="tx"' in line]
    assert loss and float(loss[0].split()[-1]) > 0, loss
finally:
    gw.send_signal(signal.SIGTERM)
    gw.wait(20)
PY
echo "srt limits ok"
