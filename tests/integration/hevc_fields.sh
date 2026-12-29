#!/usr/bin/env bash
# HEVC can code 1080i as one field per picture (1920x540 pictures at 50/s, VUI field_seq_flag;
# e.g. the Haivision Makito X4). Until 1.5.1 the decoder's 540-line fields went to the adapter
# as they were: on the CPU the field order flipped with every picture and rebuilt the adapter
# each time (no signal), on NVDEC each field was scaled into a letterboxed 1080 picture. The
# ingest now weaves the fields back into 1080i25 frames.
# The source: 1080i25 HEVC field pictures (x265 interlace=tff, encoded live: a file sent with
# -re comes in bursts, which costs drops and repeats in any format) of a bright bar that moves
# 16 pixels right per field, into two channels at once:
# - target 1080i25: source 1080i50 (the label of 1080i25), the adapter set up once, about 25
#   frames/s, no drops; each MXL field grain one field (one bar position on all rows) and the bar
#   16 pixels further on in each grain (a swapped or mixed field would step back);
# - target 1080p50: deinterlaced (bwdif), about 50 frames/s, the bar 16 pixels on per frame.
# Usage: DECODER=cpu|nvdec tests/integration/hevc_fields.sh [gateway] [flow-verify]
# SRTGW_TEST_WEB_PORT and SRTGW_TEST_SRT_PORT (and SRT_PORT + 1) move the ports, CURL the client.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${1:-$ROOT/build/mxl-srt-gateway}"
VERIFY="${2:-$(dirname "$BIN")/mxl-srt-flow-verify}"
DECODER="${DECODER:-cpu}"
WEB="${SRTGW_TEST_WEB_PORT:-18170}"
SRTP="${SRTGW_TEST_SRT_PORT:-19470}"
CURL="${CURL:-curl}"
WORK="$(mktemp -d)"
GW=""
SRC=""
trap 'rc=$?; [ "$rc" = 0 ] || tail -n 40 "$WORK/gw.log" >&2 || true; kill $SRC 2>/dev/null || true; kill $GW 2>/dev/null || true; wait $GW 2>/dev/null || true; rm -rf "$WORK"' EXIT

if ! ffmpeg -hide_banner -encoders 2>/dev/null | grep -c libx265 > /dev/null; then
  echo "SKIP: ffmpeg has no libx265"
  exit 0
fi
# 90 s live (stopped at the end); source frame n (field n) has the bar at x = 16 n. Encoded once for
# both channels: two live encodes next to two decodes are too much for the 4 CPUs of a CI runner,
# and a source that stutters costs drops.
send() {
  ffmpeg -hide_banner -loglevel error -nostdin -re \
    -f lavfi -i "color=c=0x1c1c1c:s=1920x1080:r=50[bg];color=c=0xd6d6d6:s=64x1080:r=50[bar];[bg][bar]overlay=x='mod(n*16,1856)':y=0" \
    -f lavfi -i "sine=frequency=1000:sample_rate=48000" -t 90 \
    -vf "format=yuv420p,tinterlace=mode=interleave_top,setfield=tff,separatefields" \
    -c:v libx265 -preset ultrafast -x265-params "interlace=tff:keyint=50:log-level=error" -c:a aac \
    -map 0:v -map 1:a -f tee \
    "[f=mpegts]srt://127.0.0.1:$SRTP?mode=caller&latency=120|[f=mpegts]srt://127.0.0.1:$((SRTP + 1))?mode=caller&latency=120"
}

cat > "$WORK/config.json" <<EOF
{
  "WEB_PORT": $WEB,
  "LOG_LEVEL": "info",
  "SRT_PORT_RANGE": "$SRTP-$((SRTP + 9))",
  "MXL_DOMAIN_SCAN_PATH": "$WORK/mxl",
  "MXL_OUTPUT_DOMAIN_DIR": "$WORK/mxl/out",
  "STATE_DIR": "$WORK/state",
  "DECODER": "$DECODER",
  "ENCODER": "cpu",
  "channels": [
    {"id": "fields-i25", "label": "fields i25", "direction": "ingest",
     "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": $SRTP, "latency_ms": 120},
     "target": {"width": 1920, "height": 1080, "scan": "interlaced", "rate": "25"}},
    {"id": "fields-p50", "label": "fields p50", "direction": "ingest",
     "srt": {"mode": "listener", "local_address": "127.0.0.1", "local_port": $((SRTP + 1)), "latency_ms": 120},
     "target": {"width": 1920, "height": 1080, "scan": "progressive", "rate": "50"}}
  ]
}
EOF

mkdir -p "$WORK/mxl" "$WORK/i25" "$WORK/p50"
SRTGW_CONFIG_FILE="$WORK/config.json" stdbuf -oL -eL "$BIN" > "$WORK/gw.log" 2>&1 &
GW=$!
for _ in $(seq 1 20); do
  $CURL -fsS "http://127.0.0.1:$WEB/livez" 2>/dev/null | grep -q ok && break
  sleep 0.5
done

send &
SRC=$!
# Both running (the first connection is probed and restarted), 10 s to settle (the adapter and
# the PTS mapping start up with a few drops, in every format), a 6 s window, then grains.
for _ in $(seq 1 40); do
  sleep 0.5
  running=0
  for ch in fields-i25 fields-p50; do
    $CURL -fsS "http://127.0.0.1:$WEB/api/v1/channels/$ch/status" 2>/dev/null | grep -q '"state":"running"' && running=$((running + 1))
  done
  [ "$running" = 2 ] && break
done
sleep 10
$CURL -fsS "http://127.0.0.1:$WEB/api/v1/channels/fields-i25/status" > "$WORK/i25-a.json"
$CURL -fsS "http://127.0.0.1:$WEB/api/v1/channels/fields-p50/status" > "$WORK/p50-a.json"
# decode_fps is the count of the current second so far, so it is wrong early in a second. Sampled
# once a second it is always read at the same point; so sample at all points, the median counts.
END=$((SECONDS + 6))
while [ "$SECONDS" -lt "$END" ]; do
  sleep 0.1
  for ch in i25 p50; do
    $CURL -fsS "http://127.0.0.1:$WEB/api/v1/channels/fields-$ch/status" >> "$WORK/$ch-fps.json"
    echo >> "$WORK/$ch-fps.json"
  done
done
$CURL -fsS "http://127.0.0.1:$WEB/api/v1/channels/fields-i25/status" > "$WORK/i25-b.json"
$CURL -fsS "http://127.0.0.1:$WEB/api/v1/channels/fields-p50/status" > "$WORK/p50-b.json"
VI="$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["flows"]["video"])' "$WORK/i25-a.json")"
VP="$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["flows"]["video"])' "$WORK/p50-a.json")"
"$VERIFY" "$WORK/mxl/out" "$VI" 8 "$WORK/i25" > "$WORK/verify-i25.txt" 2>&1 || true
"$VERIFY" "$WORK/mxl/out" "$VP" 8 "$WORK/p50" > "$WORK/verify-p50.txt" 2>&1 || true

python3 - "$WORK" "$DECODER" <<'PY'
import glob, json, os, struct, sys
work, decoder = sys.argv[1], sys.argv[2]
log = open(os.path.join(work, "gw.log")).read().splitlines()
events = [json.loads(line) for line in log if line.startswith("{")]
STRIDE = (1920 + 47) // 48 * 128
failed = []

def bar(data, row):
    """x of the bar's left edge in a v210 row (first luma sample above mid grey), -1 if none."""
    base = row * STRIDE
    for group in range(1920 // 6):
        w = struct.unpack_from("<4I", data, base + group * 16)
        ys = (w[0] >> 10 & 0x3FF, w[1] & 0x3FF, w[1] >> 20 & 0x3FF, w[2] >> 10 & 0x3FF, w[3] & 0x3FF, w[3] >> 20 & 0x3FF)
        for i, y in enumerate(ys):
            if y > 480:
                return group * 6 + i
    return -1

def check(channel, rate, interlaced):
    a = json.load(open(os.path.join(work, channel.split("-")[1] + "-a.json")))
    b = json.load(open(os.path.join(work, channel.split("-")[1] + "-b.json")))
    adapters = [e for e in events if e.get("event") == "adapter_configured" and e.get("channel") == channel]
    fps = sorted(json.loads(line)["decode_fps"] for line in open(os.path.join(work, channel.split("-")[1] + "-fps.json")) if line.strip())
    b["decode_fps"] = fps[len(fps) // 2]
    drops = b["drops"] - a["drops"]
    repeats = b["repeats"] - a["repeats"]
    print(f"{channel}: decoder {b['decoder']} source {b['source_format']} target {b['target_format']} state {b['state']} "
          f"decode_fps {b['decode_fps']:.1f} adapter_configured {len(adapters)} drops {drops} repeats {repeats} (over 6 s)")
    for e in adapters:
        print(f"  plan {e.get('plan')} cuda {e.get('cuda')} v210 {e.get('v210', '')}")
    if b["source_format"] != "1080i50":
        failed.append(f"{channel}: source {b['source_format']}, not 1080i50 (1080i25)")
    if len(adapters) != 1:
        failed.append(f"{channel}: adapter configured {len(adapters)} times")
    if b["state"] != "running":
        failed.append(f"{channel}: state {b['state']}")
    if abs(b["decode_fps"] - rate) > rate * 0.15:
        failed.append(f"{channel}: decode_fps {b['decode_fps']}, want about {rate}")
    if drops > 2 or repeats > 2:
        failed.append(f"{channel}: {drops} drops, {repeats} repeats")
    grains = sorted(glob.glob(os.path.join(work, channel.split("-")[1], "*.v210")), key=lambda p: int(os.path.basename(p).split(".")[0]))
    if len(grains) < 6:
        failed.append(f"{channel}: only {len(grains)} grains read")
    positions = []
    for path in grains:
        data = open(path, "rb").read()
        rows = len(data) // STRIDE
        xs = [bar(data, r) for r in range(1, rows - 1, 37)]
        positions.append(bar(data, rows // 2))
        if rows != (540 if interlaced else 1080):
            failed.append(f"{channel}: {os.path.basename(path)} has {rows} rows")
        # Interlaced: a field grain holds one field, so one bar position on every row.
        if interlaced and max(xs) - min(xs) > 4:
            failed.append(f"{channel}: {os.path.basename(path)} mixes bar positions {sorted(set(xs))}")
    steps = [b - a for a, b in zip(positions, positions[1:]) if b - a > -1000]  # not the wrap
    print(f"  bar x per grain {positions}")
    if not steps or any(abs(step - 16) > 4 for step in steps):
        failed.append(f"{channel}: bar steps {steps}, want 16 per grain")

weaves = [e for e in events if e.get("event") == "field_weave_started"]
print("field_weave_started:", [(e["channel"], e["first_field"], e["nvdec"]) for e in weaves])
check("fields-i25", 25, True)
check("fields-p50", 50, False)
rebuilds = [e for e in events if e.get("event") == "adapter_rebuilds"]
if rebuilds:
    failed.append(f"adapter_rebuilds warnings: {len(rebuilds)}")
if decoder == "nvdec" and not all(e["nvdec"] == "true" for e in weaves):
    failed.append("not decoded on NVDEC")
if failed:
    print("FAIL:\n  " + "\n  ".join(failed))
    sys.exit(1)
PY
echo "PASS: HEVC field pictures ($DECODER)"
