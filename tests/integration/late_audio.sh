#!/usr/bin/env bash
# An ingest whose source sends its audio later than sync_latency_ms (against the video's PTS ->
# TAI mapping) must hold the audio back and write it without gaps. 1.5.1 never aligned such a
# source (it recorded the lateness only once aligned), so the audio queue ran short and the writer
# padded it with silence: about 12 % exact zeros, 3 to 5 runs a second (a user report; VLC played
# the same stream fine).
# 1. late: an ffmpeg sender (720p50 H.264 + a continuous 1 kHz AAC tone) whose video PTS are 320 ms
#    after its DTS, so its audio is 320 ms late by the mapping; sync_latency_ms 120. (320 ms is 16
#    frames: a shift of part of a frame makes the video PTS jitter.)
# 2. on time: the same sender without the shift.
# Each: 5 s to settle, then 20 s of the ingest's MXL audio (channel 0): less than 1 % exact zeros,
# no run of exact zeros of 1920 samples (two grains) or more, audio_underrun_samples grows by less
# than 1920, and the late source is held. (A rise of the hold still inserts some silence at once,
# by design: runs of 50 to 820 samples, a few in 20 s; and the queue still runs short by a few ms
# now and then: 0 to 100 samples in 20 s at 50p, more at 25p. 1.5.1: about 80 000.)
# The MXL domain is in /dev/shm when there is one: a domain on a busy disk stalls the writer.
# Usage: tests/integration/late_audio.sh [gateway]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${1:-$ROOT/build/mxl-srt-gateway}"
WORK="$(mktemp -d -p /dev/shm 2>/dev/null || mktemp -d)"
GW=""
SRC=""
trap 'rc=$?; [ "$rc" = 0 ] || tail -n 40 "$WORK/gw.log" >&2 || true; kill $GW $SRC 2>/dev/null || true; wait $GW 2>/dev/null || true; rm -rf "$WORK"' EXIT

cat > "$WORK/config.json" <<EOF
{
  "WEB_PORT": 18200,
  "LOG_LEVEL": "info",
  "SRT_PORT_RANGE": "19800-19899",
  "MXL_DOMAIN_SCAN_PATH": "$WORK/mxl",
  "MXL_OUTPUT_DOMAIN_DIR": "$WORK/mxl/out",
  "STATE_DIR": "$WORK/state",
  "DECODER": "cpu",
  "ENCODER": "cpu",
  "channels": [
    {
      "id": "rx-late",
      "label": "RX late audio",
      "direction": "ingest",
      "sync_latency_ms": 120,
      "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19810, "latency_ms": 120},
      "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "50"}
    }
  ]
}
EOF

status() {
  python3 -c 'import json, sys, urllib.request; d = json.load(urllib.request.urlopen("http://127.0.0.1:18200/api/v1/channels/rx-late/status", timeout=5)); print(eval(sys.argv[1]))' "$1"
}
# send [ffmpeg output options...]
send() {
  "${FFMPEG:-ffmpeg}" -hide_banner -loglevel error -re \
    -f lavfi -i "testsrc2=s=1280x720:r=50" -f lavfi -i "sine=frequency=1000:sample_rate=48000" -t 120 \
    -c:v libx264 -preset ultrafast -tune zerolatency -pix_fmt yuv420p -g 50 -c:a aac -ac 2 \
    "$@" -f mpegts "srt://127.0.0.1:19810?mode=caller&latency=120000" &
  SRC=$!
}
stop_source() {
  kill -KILL "$SRC" 2>/dev/null || true
  wait "$SRC" 2>/dev/null || true
  SRC=""
}
# measure <what> <min hold ms>
measure() {
  local what="$1" hold="$2" flow before after rc=0
  for _ in $(seq 1 40); do
    [ "$(status 'd["state"]' 2>/dev/null || true)" = running ] && break
    sleep 0.5
  done
  sleep 5
  flow="$(status 'd["flows"]["audio"][0]')"
  before="$(status 'd.get("audio_underrun_samples", 0)')"
  python3 - "$WORK/mxl/out" "$flow" 20 "$what" <<'PY' || rc=$?
import mmap, os, struct, sys, time
domain, flow, seconds, what = sys.argv[1], sys.argv[2], float(sys.argv[3]), sys.argv[4]
path = os.path.join(domain, flow + ".mxl-flow")
data = open(os.path.join(path, "data"), "rb", buffering=0)
data.seek(140)
length = struct.unpack("<I", data.read(4))[0]
ring = mmap.mmap(os.open(os.path.join(path, "channels"), os.O_RDONLY), 0, access=mmap.ACCESS_READ)
def head():
    # 200 ms behind the head: written for sure.
    data.seek(200)
    return struct.unpack("<Q", data.read(8))[0] - 9600
pos, run, runs, total, zeros = head(), 0, [], 0, 0
end = time.time() + seconds
while time.time() < end:
    h = head()
    while pos < h:
        n = min(h - pos, length - pos % length)
        values = struct.unpack_from("<%df" % n, ring, (pos % length) * 4)
        for v in values:
            if v == 0.0:
                run += 1
            else:
                if run >= 48:
                    runs.append(run)
                run = 0
        zeros += values.count(0.0)
        total += n
        pos += n
    time.sleep(0.05)
share = 100.0 * zeros / max(1, total)
print("%s: %d samples, %.2f %% exact zeros, runs of 48 or more: %s" % (what, total, share, sorted(runs)))
assert total > 48000 * seconds * 0.9, f"{what}: only {total} samples written"
assert share < 1 and max(runs, default=0) < 1920, f"{what}: gaps of silence in the audio"
PY
  after="$(status 'd.get("audio_underrun_samples", 0)')"
  echo "$what: audio_underrun_samples $before -> $after, audio_hold_ms $(status 'd.get("audio_hold_ms")'), audio_fifo_ms $(status 'd["audio_fifo_ms"]')"
  [ "$rc" = 0 ] || exit 1
  [ $((after - before)) -lt 1920 ] || { echo "$what: the writer padded the audio" >&2; exit 1; }
  python3 -c 'import sys; sys.exit(0 if float(sys.argv[1]) >= float(sys.argv[2]) else 1)' "$(status 'd.get("audio_hold_ms", 0)')" "$hold" ||
    { echo "$what: audio hold below $hold ms" >&2; exit 1; }
}

mkdir -p "$WORK/mxl"
SRTGW_CONFIG_FILE="$WORK/config.json" stdbuf -oL -eL "$BIN" > "$WORK/gw.log" 2>&1 &
GW=$!
for _ in $(seq 1 20); do
  status 'd["state"]' >/dev/null 2>&1 && break
  sleep 0.5
done

send -bsf:v "setts=pts=PTS+0.32/TB"
measure "audio 320 ms late" 100
stop_source
sleep 1.5
send
measure "audio on time" 0
stop_source
echo "late_audio ok"
