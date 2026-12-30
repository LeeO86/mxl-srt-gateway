#!/usr/bin/env bash
# The settings API: an import applies LOG_LEVEL at once, a change that cannot be saved does not
# apply, values of the environment stay out of the file, null resets a setting, settings that follow
# another one follow it, restart_required only for what needs it, unknown keys are named, and
# the old default of `overhead` in a file of 1.7.0 is moved.
# Usage: tests/integration/settings.sh [gateway]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${1:-$ROOT/build/mxl-srt-gateway}"
WORK="$(mktemp -d)"
trap 'rc=$?; if [ "$rc" != 0 ]; then tail -n 40 "$WORK/gw.log" >&2 || true; fi; rm -rf "$WORK"' EXIT
mkdir -p "$WORK/mxl" "$WORK/state"
cat > "$WORK/config.json" <<JSON
{
  "WEB_PORT": 18156, "SRT_PORT_RANGE": "19320-19329", "NMOS_PORT": 13298, "NMOS_REGISTRY_PORT": 3210, "NMOS_QUERY_PORT": 3211,
  "MXL_DOMAIN_SCAN_PATH": "$WORK/mxl", "MXL_OUTPUT_DOMAIN_DIR": "$WORK/mxl/out", "STATE_DIR": "$WORK/state",
  "DECODER": "cpu", "ENCODER": "cpu", "channels": []
}
JSON

python3 - "$BIN" "$WORK" <<'PY'
import json, os, signal, subprocess, sys, time, urllib.error, urllib.request
binary, work = sys.argv[1:3]
path = work + "/config.json"
gw = None
failed = []

def req(url, method="GET", body=None):
    data = body.encode() if isinstance(body, str) else None if body is None else json.dumps(body).encode()
    try:
        with urllib.request.urlopen(urllib.request.Request("http://127.0.0.1:18156" + url, data=data, method=method), timeout=5) as r:
            return r.status, json.loads(r.read())
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read())

def start(**env):
    global gw
    gw = subprocess.Popen([binary], env={**os.environ, "SRTGW_CONFIG_FILE": path, **env}, stdout=open(work + "/gw.log", "a"), stderr=subprocess.STDOUT)
    for _ in range(50):
        try:
            return req("/api/v1/config")[1]
        except OSError:
            time.sleep(0.2)
    sys.exit("the gateway does not answer")

def stop():
    gw.send_signal(signal.SIGTERM)
    gw.wait(20)

def check(what, ok, detail=""):
    print("ok  " if ok else "FAIL", what, "" if ok else detail)
    if not ok:
        failed.append(what)

put = lambda body: req("/api/v1/config", "PUT", body)
load = lambda body: req("/api/v1/config/import", "POST", body)
log = lambda: open(work + "/gw.log").read()

try:
    start(NMOS_LABEL="from env")
    # Restart
    code, answer = put({"SRT_PEER_URL_HOST": "edge.example", "WIDGET_FRAME_ANCESTORS": "'none'"})
    check("settings that apply at once need no restart", code == 200 and not answer["restart_required"], answer)
    code, answer = load(req("/api/v1/config/export")[1])
    check("an import of the own export needs no restart", code == 200 and not answer["restart_required"], answer)
    check("the own export has nothing unknown", "warnings" not in answer, answer.get("warnings"))
    # Registry
    code, answer = put({"NMOS_REGISTRY_PORT": 4000})
    check("the query port follows the registry", answer.get("NMOS_QUERY_PORT") == 4001, answer.get("NMOS_QUERY_PORT"))
    check("a changed port needs a restart", answer["restart_required"])
    # Environment
    saved = json.load(open(path))
    check("a value of the environment is not in the file", "NMOS_LABEL" not in saved, saved.get("NMOS_LABEL"))
    code, answer = put({"NMOS_LABEL": "other"})
    check("a change of it is said to have no effect", code == 200 and "NMOS_LABEL" in str(answer.get("warnings")), answer.get("warnings"))
    # Reset
    put({"SHUTDOWN_TIMEOUT_S": 30})
    code, answer = put({"SHUTDOWN_TIMEOUT_S": None})
    check("null resets", code == 200 and answer["SHUTDOWN_TIMEOUT_S"] == 10, answer.get("SHUTDOWN_TIMEOUT_S"))
    # Unknown keys
    code, answer = put({"LOGLEVEL": "debug"})
    check("an unknown setting is named", code == 200 and "LOGLEVEL" in str(answer.get("warnings")), answer.get("warnings"))
    code, answer = load("LOGLEVEL=debug\n")
    check("also in KEY=value lines", code == 200 and "LOGLEVEL" in str(answer.get("warnings")), answer.get("warnings"))
    code, answer = req("/api/v1/channels", "POST", {"id": "a", "srt": {"mode": "listener", "local_port": 19320, "latency": 80}})
    check("and in a channel", code == 200 and "srt.latency" in str(answer.get("warnings")), answer)
    check("and in the log", '"event":"config_not_applied"' in log())
    code, answer = req("/api/v1/channels/a", "PUT", answer)
    check("the answer can be sent back", code == 200 and "warnings" not in answer, answer)
    # A volume that is full: like /dev/full, no byte is written.
    full = lambda: os.path.lexists(path + ".tmp") or os.symlink("/dev/full", path + ".tmp")
    full()
    code, answer = req("/api/v1/channels/a", "PUT", {"label": "not saved"})
    check("a change that cannot be saved is refused", code == 400, code)
    check("and does not apply", req("/api/v1/channels/a")[1]["label"] != "not saved")
    full()
    code, answer = put({"LOG_LEVEL": "error"})
    check("the same for a setting", code == 400 and req("/api/v1/config")[1]["LOG_LEVEL"] == "info")
    if os.path.lexists(path + ".tmp"):
        os.remove(path + ".tmp")
    # LOG_LEVEL with an import
    def logs(label): # whether a restart of the channel is logged (info)
        size = len(log())
        req("/api/v1/channels/a", "PUT", {"label": label, "srt": {"latency_ms": 100 + len(log()) % 100}})
        time.sleep(1)
        return len(log()) > size
    check("a channel's restart is logged", logs("one"))
    load("LOG_LEVEL=error\n")
    check("an import applies LOG_LEVEL (KEY=value)", not logs("two"))
    load({**req("/api/v1/config/export")[1], "LOG_LEVEL": "info"})
    check("an import applies LOG_LEVEL (JSON)", logs("three"))
    stop()
    config = start()
    check("without the variable the label is empty again", config["NMOS_LABEL"] == "", config["NMOS_LABEL"])
    stop()
    # A file of 1.7.0, with the old default for `overhead`, that cannot be written
    old = json.load(open(path))
    del old["file_version"]
    out = lambda name, port, overhead: {"id": name, "direction": "egress", "srt": {"mode": "listener", "local_port": port, "overhead": overhead}}
    old["channels"] = [out("x", 19321, 25), out("y", 19322, 40)]
    json.dump(old, open(path, "w"))
    os.symlink("/dev/full", path + ".tmp")
    text = open(path).read()
    size = len(log())
    values = [c["srt"]["overhead"] for c in start()["channels"]]
    check("an old overhead of 25 is 50 now, another one stays", values == [50, 40], values)
    check("with one line in the log", log()[size:].count('"event":"overhead_moved","channels":"x"') == 1)
    check("and the file is as it was", open(path).read() == text)
finally:
    stop()
sys.exit(1 if failed else 0)
PY
echo "settings ok"
