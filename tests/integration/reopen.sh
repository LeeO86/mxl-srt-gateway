#!/usr/bin/env bash
# An egress reads an MXL flow whose writer restarts: the writer deletes the flow on exit and
# creates it again under the same id (new files). The egress must open the new flow within ~1 s
# (video frames move again, audio is back) and keep no mapping of the deleted files. A new
# activation of the same flow and a channel restart open the flow fresh. The audio may come from
# another domain than the video, or without a video.
# Usage: tests/integration/reopen.sh [gateway] [flow-writer]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${1:-$ROOT/build/mxl-srt-gateway}"
WRITER="${2:-$(dirname "$BIN")/mxl-srt-flow-writer}"
WORK="$(mktemp -d)"
API=http://127.0.0.1:18130/api/v1
SRC_ID=5a5a5a5a-0000-4000-8000-000000000001
VIDEO=5a5a5a5a-0000-4000-8000-0000000000aa
AUDIO=5a5a5a5a-0000-4000-8000-0000000000bb
WPID=""
WPID2=""
GW=""
trap 'rc=$?; [ "$rc" = 0 ] || tail -n 40 "$WORK/gw.log" >&2 || true; kill $GW $WPID $WPID2 2>/dev/null || true; rm -rf "$WORK"' EXIT

cat > "$WORK/config.json" <<EOF
{
  "WEB_PORT": 18130,
  "LOG_LEVEL": "info",
  "SRT_PORT_RANGE": "19100-19199",
  "MXL_DOMAIN_SCAN_PATH": "$WORK/mxl",
  "MXL_OUTPUT_DOMAIN_DIR": "$WORK/mxl/out",
  "STATE_DIR": "$WORK/state",
  "ENCODER": "cpu",
  "channels": [
    {
      "id": "tx1",
      "label": "TX1",
      "direction": "egress",
      "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19102, "latency_ms": 120},
      "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"},
      "egress": {"codec": "h264", "bitrate": 2000000, "preset": "ultrafast", "tune": "zerolatency",
                 "audio_tracks": [{"codec": "s302m", "layout": "stereo", "channels": [0, 1], "language": "eng"}]}
    }
  ]
}
EOF

# A writer: video and audio (DC 0.1 on channel 1) until it is stopped. It deletes its flows when
# it exits. `start_writer mirror` writes the same flows into the directory of a mirror.
start_writer() {
  local dir="$WORK/mxl/${1:-src}"
  "$WRITER" "$dir" "$SRC_ID" "$VIDEO" 120 "$AUDIO" &
  WPID=$!
  for _ in $(seq 1 40); do
    [ -e "$dir/$VIDEO.mxl-flow/data" ] && [ -e "$dir/$AUDIO.mxl-flow/data" ] && return 0
    sleep 0.05
  done
  echo "writer did not create the flows" >&2
  exit 1
}
stop_writer() {
  kill -TERM "$WPID"
  wait "$WPID"
  WPID=""
  for _ in $(seq 1 40); do
    [ ! -e "$WORK/mxl/src/$VIDEO.mxl-flow" ] && [ ! -e "$WORK/mxl/src/$AUDIO.mxl-flow" ] && return 0
    sleep 0.05
  done
  echo "the flow was not deleted with its writer" >&2
  exit 1
}
# Activates (or with "false" deactivates) the route, as an IS-05 activation does.
route() {
  curl -fsS -X POST "$API/channels/tx1/route" -H 'content-type: application/json' \
    -d "{\"video_active\":${1:-true},\"video_domain\":\"$SRC_ID\",\"video_flow\":\"$VIDEO\",\"audio_flow\":\"$AUDIO\"}" >/dev/null
}
# The readers are released: no file of the flows stays mapped in the gateway (up to 10 s).
wait_released() {
  for i in $(seq 1 40); do
    grep -qE "($VIDEO|$AUDIO)\.mxl-flow/" "/proc/$GW/maps" || return 0
    sleep 0.25
  done
  echo "$1: the gateway still maps the flow" >&2
  exit 1
}
# Over 2 s the egress must pick a new source frame for nearly every output frame (a reader on
# the deleted files repeats its last frame: every output frame is a repeat).
check_moving() {
  python3 - "$1" <<'PY'
import json, sys, time, urllib.request
url = "http://127.0.0.1:18130/api/v1/channels/tx1/status"
a = json.load(urllib.request.urlopen(url))
time.sleep(2)
b = json.load(urllib.request.urlopen(url))
frames, repeats = b["frames"] - a["frames"], b["repeats"] - a["repeats"]
print(sys.argv[1], "state", b["state"], "frames", frames, "repeats", repeats)
assert b["state"] == "running", b
assert frames >= 40 and repeats <= frames // 10, (frames, repeats)
PY
}
# No mapping of a deleted flow file is left in the gateway.
check_no_deleted() {
  if grep -E "($VIDEO|$AUDIO)\.mxl-flow/.*\(deleted\)" "/proc/$GW/maps"; then
    echo "$1: the gateway still maps the deleted flow" >&2
    exit 1
  fi
}
# The egress audio, decoded: channel 1 carries the writer's DC 0.1 (-20 dBFS).
check_audio() {
  ffmpeg -hide_banner -nostats -i "srt://127.0.0.1:19102?mode=caller&transtype=live&latency=200" -t 1.5 -map 0:a:0 -af volumedetect -f null - \
    > "$WORK/audio.log" 2>&1 || true
  local peak
  peak="$(sed -n 's/.*max_volume: \(-\?[0-9.]*\) dB.*/\1/p' "$WORK/audio.log" | tail -1)"
  echo "$1 audio peak ${peak:-none} dB"
  python3 -c "import sys; sys.exit(0 if '$peak' and float('$peak') > -30 else 1)" || { tail -20 "$WORK/audio.log" >&2; exit 1; }
}
count() {
  grep -c "$1" "$WORK/gw.log" || true
}

mkdir -p "$WORK/mxl"
start_writer
start_gateway() {
  SRTGW_CONFIG_FILE="$WORK/config.json" stdbuf -oL -eL "$BIN" >> "$WORK/gw.log" 2>&1 &
  GW=$!
  for _ in $(seq 1 20); do
    curl -fsS http://127.0.0.1:18130/livez 2>/dev/null | grep -q ok && break
    sleep 0.5
  done
}
start_gateway
route
sleep 2
check_moving "first flow"
check_audio "first flow"

# A route request that is broken or has a wrong type gets 400 and changes nothing.
before="$(count '"event":"route_updated"')"
for body in '{"video_flow":' '[]' '' '{"video_flow":5}' "{\"video_active\":\"no\",\"video_flow\":\"$VIDEO\"}" "{\"video_flow\":\"$VIDEO\",\"audio_domain\":{}}"; do
  code="$(curl -s -o /dev/null -w '%{http_code}' -X POST "$API/channels/tx1/route" -H 'content-type: application/json' -d "$body")"
  [ "$code" = 400 ] || { echo "route request '$body': $code, not 400" >&2; exit 1; }
done
[ "$(count '"event":"route_updated"')" = "$before" ] || { echo "a bad route request changed the route" >&2; exit 1; }
check_moving "after bad route requests"

# The writer restarts: same flow ids, new files.
stop_writer
start_writer
sleep 1.5
grep -q '"event":"mxl_flow_reopen","channel":"tx1","reason":"recreated"' "$WORK/gw.log"
check_moving "re-created flow"
check_no_deleted "re-created flow"
check_audio "re-created flow"
curl -fsS http://127.0.0.1:18130/metrics | grep -E '^mxl_srt_gateway_mxl_flow_reopens_total\{channel="tx1",reason="recreated"\} [1-9]'

# A new activation of the same flow opens it again.
before="$(count '"event":"mxl_flow_open","channel":"tx1","reason":"activation"')"
route
sleep 1
after="$(count '"event":"mxl_flow_open","channel":"tx1","reason":"activation"')"
[ "$after" -gt "$before" ] || { echo "re-activation did not open the flow again" >&2; exit 1; }
check_moving "re-activated"

# A steady flow is never reopened: no mxl_flow_reopen line in 10 s.
before="$(count '"event":"mxl_flow_reopen"')"
sleep 10
after="$(count '"event":"mxl_flow_reopen"')"
[ "$after" = "$before" ] || { echo "a steady flow was reopened $((after - before)) times" >&2; exit 1; }
echo "steady flow: no reopen in 10 s"

# A paused writer (flows kept, heads still) costs exactly one stall reopen of video and audio,
# and the egress follows the writer again when it resumes.
before="$(count '"event":"mxl_flow_reopen","channel":"tx1","reason":"stalled"')"
kill -USR1 "$WPID"
sleep 4
curl -fsS "$API/channels/tx1/status" | python3 -c '
import json, sys
s = json.load(sys.stdin)
print("paused writer state", s["state"], "repeated", s["repeated_frames"], "slate", s["slate_frames"])
# Not the last picture as if it were live: hold_ms (500), then the slate.
assert s["state"] == "no_signal" and s["repeated_frames"] >= 10 and s["slate_frames"] >= 60, s'
after="$(count '"event":"mxl_flow_reopen","channel":"tx1","reason":"stalled"')"
[ "$((after - before))" = 1 ] || { echo "a paused writer gave $((after - before)) stall reopens, not 1" >&2; exit 1; }
grep '"reason":"stalled"' "$WORK/gw.log" | tail -1 | grep -q "\"video\":\"$VIDEO\",\"audio\":\"$AUDIO\""
curl -fsS http://127.0.0.1:18130/metrics | grep -E '^mxl_srt_gateway_mxl_flow_reopens_total\{channel="tx1",reason="stalled"\} 1$'
kill -USR1 "$WPID"
sleep 1.5
check_moving "resumed writer"
echo "paused writer: one stall reopen"

# IS-05 off, the writer restarts meanwhile, IS-05 on: the deactivation released the readers and
# the activation opens the new flow.
route false
wait_released "deactivated route"
stop_writer
start_writer
route
sleep 1.5
check_moving "deactivated and activated again"
check_no_deleted "deactivated and activated again"
check_audio "deactivated and activated again"

# The channel stops, the writer restarts meanwhile, the channel starts again: the restarted
# channel reads the new flow, not the reader the stopped one had open.
curl -fsS -X PUT "$API/channels/tx1" -H 'content-type: application/json' -d '{"enabled": false}' >/dev/null
wait_released "stopped channel"
stop_writer
start_writer
check_no_deleted "stopped channel"
before="$(count '"event":"mxl_flow_open","channel":"tx1","reason":"activation"')"
curl -fsS -X PUT "$API/channels/tx1" -H 'content-type: application/json' -d '{"enabled": true}' >/dev/null
sleep 2
after="$(count '"event":"mxl_flow_open","channel":"tx1","reason":"activation"')"
[ "$after" -gt "$before" ] || { echo "the restarted channel did not open the flow" >&2; exit 1; }
check_moving "restarted channel"
check_no_deleted "restarted channel"
check_audio "restarted channel"

# Audio from another domain than the video (a mixer next to a vision mixer), then audio alone.
"$WRITER" "$WORK/mxl/src2" 5a5a5a5a-0000-4000-8000-000000000002 "${VIDEO/%aa/ac}" 120 "${AUDIO/%bb/bc}" &
WPID2=$!
curl -fsS -X POST "$API/channels/tx1/route" -H 'content-type: application/json' \
  -d "{\"video_domain\":\"$SRC_ID\",\"video_flow\":\"$VIDEO\",\"audio_domain\":\"5a5a5a5a-0000-4000-8000-000000000002\",\"audio_flow\":\"${AUDIO/%bb/bc}\"}" >/dev/null
sleep 2
check_moving "audio from another domain"
check_audio "audio from another domain"
curl -fsS -X POST "$API/channels/tx1/route" -H 'content-type: application/json' \
  -d "{\"video_active\":false,\"video_flow\":\"$VIDEO\",\"audio_active\":true,\"audio_domain\":\"$SRC_ID\",\"audio_flow\":\"$AUDIO\"}" >/dev/null
sleep 2
check_audio "audio without video"

# The flow is replaced after its last grain was invalid, then by one with another rate and raster.
route
sleep 1
kill -USR2 "$WPID"
sleep 0.2
stop_writer
SRTGW_WRITER_RATE=50 SRTGW_WRITER_HEIGHT=1080 start_writer
sleep 1.5
check_moving "replaced after an invalid grain by 1080p50"
check_audio "replaced after an invalid grain by 1080p50"

# A source with another raster than the target stands still (paused, killed with its files left) or
# writes only invalid grains: the slate has the target's raster, the process goes on. A gateway that
# just started each time: whether a read past the end of the slate crashes depends on the memory.
no_signal() {
  sleep 3
  curl -fsS "$API/channels/tx1/status" | python3 -c '
import json, sys
s = json.load(sys.stdin)
print(sys.argv[1], "state", s["state"], "slate", s["slate_frames"], s["source_format"])
assert s["state"] == "no_signal" and s["source_format"] == s["target_format"], s' "$1" || { echo "$1: no answer or wrong state" >&2; exit 1; }
}
for scan in p i; do
  for how in paused invalid killed; do
    kill -TERM "$GW"
    wait "$GW" || [ $? = 143 ]
    stop_writer
    start_gateway
    SRTGW_WRITER_HEIGHT=1080 SRTGW_WRITER_SCAN=$scan start_writer
    route
    sleep 2
    check_moving "1080$scan source"
    case "$how" in
      paused) kill -USR1 "$WPID" ;;
      invalid) kill -USR2 "$WPID" ;;
      killed) kill -KILL "$WPID"; wait "$WPID" || true ;;
    esac
    no_signal "1080$scan source $how"
    if [ "$how" = killed ]; then
      SRTGW_WRITER_HEIGHT=1080 SRTGW_WRITER_SCAN=$scan start_writer
      sleep 2
      check_moving "1080$scan source is back"
    fi
  done
done

# Two directories with the source's domain id, the origin (src) and a mirror, as after a source
# moved to or from this host. A killed writer leaves its files: the egress takes the directory where
# the flow is written now, also while it reads, and does not switch between two dead ones.
kill_writer() {
  kill -KILL "$WPID"
  wait "$WPID" || true
}
moves() { count '"event":"mxl_flow_moved"'; }
reopens() { count '"event":"mxl_flow_reopen"'; }
stop_writer
mkdir "$WORK/mxl/mirror"
echo "{\"id\":\"$SRC_ID\",\"x-mxl-fabrics-agent\":{}}" > "$WORK/mxl/mirror/domain_def.json"
start_writer
route
sleep 2
check_moving "origin"
from=origin
for to in mirror src mirror; do
  kill_writer
  before="$(moves)"
  start_writer "$to"
  sleep 3.5
  [ "$(moves)" = "$((before + 2))" ] || { echo "from $from to $to: $(($(moves) - before)) moves, not video and audio" >&2; exit 1; }
  check_moving "moved from $from to $to"
  check_audio "moved from $from to $to"
  from=$to
done
route
sleep 1.5
check_moving "activated with dead files in the origin"
check_audio "activated with dead files in the origin"
kill_writer
before="$(moves)"
reopened="$(reopens)"
no_signal "dead files in both"
sleep 4
[ "$(moves)" = "$before" ] && [ "$(($(reopens) - reopened))" = 1 ] || { echo "dead files in both: $(($(moves) - before)) moves, $(($(reopens) - reopened)) reopens" >&2; exit 1; }
start_writer
sleep 3.5
check_moving "back in the origin"

# The flow is nowhere when the route is activated, then only in the mirror.
stop_writer
rm -r "$WORK/mxl/mirror/$VIDEO.mxl-flow" "$WORK/mxl/mirror/$AUDIO.mxl-flow"
route
sleep 1.5
start_writer mirror
sleep 2.5
check_moving "appeared later in the mirror"
check_audio "appeared later in the mirror"

# Only the audio moves; the video comes from another domain.
curl -fsS -X POST "$API/channels/tx1/route" -H 'content-type: application/json' \
  -d "{\"video_domain\":\"5a5a5a5a-0000-4000-8000-000000000002\",\"video_flow\":\"${VIDEO/%aa/ac}\",\"audio_domain\":\"$SRC_ID\",\"audio_flow\":\"$AUDIO\"}" >/dev/null
"$WRITER" "$WORK/mxl/src2" 5a5a5a5a-0000-4000-8000-000000000002 "${VIDEO/%aa/ac}" 120 "${AUDIO/%bb/bc}" &
WPID2=$!
sleep 2
kill_writer
start_writer
sleep 3
check_moving "audio moved to the origin"
check_audio "audio moved to the origin"

# Files that another tool copied: MXL calls them invalid on every read. Opened again at most every
# 2 s, and the real flow is read once it is there.
cp -r "$WORK/mxl/src/$VIDEO.mxl-flow" "$WORK/copied"
kill_writer
copy="$WORK/mxl/src/$VIDEO.mxl-flow"
rm -r "$copy" "$WORK/mxl/mirror/$VIDEO.mxl-flow" "$WORK/mxl/mirror/$AUDIO.mxl-flow"
mv "$WORK/copied" "$copy"
route
before="$(reopens)"
sleep 8
after="$(reopens)"
echo "copied flow files: $((after - before)) reopens in 8 s"
[ "$((after - before))" -le 6 ] || exit 1
rm -r "$copy"
start_writer
sleep 3
check_moving "written again after the copy"

kill -TERM "$GW"
wait "$GW" || [ $? = 143 ]
echo "reopen ok"
