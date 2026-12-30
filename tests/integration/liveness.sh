#!/usr/bin/env bash
# /livez: 200 without any SRT peer, input or registry; 503 with the thread's name when a media thread
# has not moved for 10 s; 200 again when it moves. The egress thread is held for real: it looks for
# its source's domain, and one domain_def.json is a FIFO that nobody writes. A config save that hangs
# on its volume for longer than that does not count: no media thread waits for it.
# Usage: tests/integration/liveness.sh [gateway]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${1:-$ROOT/build/mxl-srt-gateway}"
WORK="$(mktemp -d)"
WEB=http://127.0.0.1:18148
GW=""
trap 'rc=$?; if [ "$rc" != 0 ]; then tail -n 40 "$WORK/gw.log" >&2 || true; fi; kill -KILL $GW 2>/dev/null || true; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/mxl/src" "$WORK/state"
cat > "$WORK/config.json" <<JSON
{
  "WEB_PORT": 18148, "SRT_PORT_RANGE": "19260-19269", "NMOS_PORT": 13288,
  "MXL_DOMAIN_SCAN_PATH": "$WORK/mxl", "MXL_OUTPUT_DOMAIN_DIR": "$WORK/mxl/out", "STATE_DIR": "$WORK/state",
  "DECODER": "cpu", "ENCODER": "cpu",
  "channels": [
    {"id": "rx1", "label": "RX1", "direction": "ingest",
     "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19260},
     "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"}},
    {"id": "tx1", "label": "TX1", "direction": "egress",
     "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": 19261},
     "target": {"width": 1280, "height": 720, "scan": "progressive", "rate": "25"},
     "egress": {"codec": "h264", "bitrate": 2000000, "preset": "ultrafast", "tune": "zerolatency", "audio_preset": "stereo"}}]
}
JSON
livez() { curl -s -m 3 -w ' %{http_code}' "$WEB/livez" || true; }
# Waits up to $1 s until /livez has the text $2.
wait_livez() {
  local answer=""
  for _ in $(seq 1 $(($1 * 4))); do
    answer="$(livez)"
    case "$answer" in *"$2"*) return 0 ;; esac
    sleep 0.25
  done
  echo "/livez: expected '$2', got: $answer" >&2
  exit 1
}

SRTGW_CONFIG_FILE="$WORK/config.json" "$BIN" > "$WORK/gw.log" 2>&1 &
GW=$!
wait_livez 15 " 200"
for _ in $(seq 1 13); do
  case "$(livez)" in *" 200") ;; *) echo "/livez is not 200 without inputs: $(livez)" >&2; exit 1 ;; esac
  sleep 1
done
echo "200 without peers and inputs ok"

# tx1 looks for a source that is missing, and the save of rx1 hangs: its temporary file is a FIFO.
curl -fsS -X POST "$WEB/api/v1/channels/tx1/route" -d '{"video_domain":"5a5a5a5a-0000-4000-8000-000000000002","video_flow":"5a5a5a5a-0000-4000-8000-0000000000ab"}' >/dev/null
mkfifo "$WORK/config.json.tmp"
curl -s -X PUT "$WEB/api/v1/channels/rx1" -d '{"label":"Saved"}' > "$WORK/save.txt" &
SAVE=$!
for _ in $(seq 1 13); do
  sleep 1
  case "$(livez)" in *" 200") ;; *) echo "/livez is not 200 while a save hangs: $(livez)" >&2; exit 1 ;; esac
done
kill -0 "$SAVE" || { echo "the save did not hang: $(cat "$WORK/save.txt")" >&2; exit 1; }
timeout 5 cat "$WORK/config.json.tmp" > /dev/null
wait "$SAVE"
grep -q "cannot write" "$WORK/save.txt" || { echo "the failed save was not reported: $(cat "$WORK/save.txt")" >&2; exit 1; }
# What was not saved does not apply either, and the next save works.
curl -fsS "$WEB/api/v1/channels/rx1" | grep -q '"label":"RX1"' || { echo "a change that was not saved applies" >&2; exit 1; }
curl -fsS -X PUT "$WEB/api/v1/channels/rx1" -d '{"label":"Saved later"}' > /dev/null
grep -q '"label":"Saved later"' "$WORK/config.json"
echo "200 while a config save hangs ok"

mkfifo "$WORK/mxl/src/domain_def.json"
curl -fsS -X POST "$WEB/api/v1/channels/tx1/route" -d '{"video_domain":"5a5a5a5a-0000-4000-8000-000000000001","video_flow":"5a5a5a5a-0000-4000-8000-0000000000aa"}' >/dev/null
sleep 5
case "$(livez)" in *" 200") ;; *) echo "/livez failed before 10 s" >&2; exit 1 ;; esac
wait_livez 10 "tx1 egress"
wait_livez 1 " 503"
grep -q '"event":"media_thread_stalled","thread":"tx1 egress"' "$WORK/gw.log" || { sleep 1; grep -q '"event":"media_thread_stalled","thread":"tx1 egress"' "$WORK/gw.log"; }
echo "503 with the thread's name ok"

# The thread reads an empty file, and later looks find a real one.
exec 9<>"$WORK/mxl/src/domain_def.json"
mv "$WORK/mxl/src/domain_def.json" "$WORK/fifo"
exec 9>&-
wait_livez 10 " 200"
echo "200 again ok"
kill -TERM "$GW"
rc=0; wait "$GW" || rc=$?
GW=""
[ "$rc" = 143 ] || { echo "exit $rc" >&2; exit 1; }
echo "liveness ok"
