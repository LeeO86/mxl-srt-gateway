# mxl-srt-gateway

Bridges compressed SRT contribution streams and uncompressed MXL flows, in both
directions, on one host.

Part of [mxl-stack](https://github.com/LeeO86/mxl-stack), a collection of open-source MXL media functions with Docker Compose and Kubernetes examples.

![mxl-srt-gateway dashboard: an SRT ingest and an egress channel](docs/images/web-ui.png)

- **Ingest (SRT → MXL):** MPEG-TS over SRT, decode, adapt to the target raster,
  frame-synchronise to TAI, write `video/v210` and `audio/float32`.
- **Egress (MXL → SRT):** read MXL, optionally adapt, encode, mux MPEG-TS, send SRT.

One process serves many channels. A failing channel does not stop the others.
The MXL side is a normal NMOS node (IS-04 / IS-05, BCP-007-03). The SRT side is
configured in the UI, the REST API or `SRTGW_CONFIG_FILE`.

The gateway's own source code is **MIT** (`LICENSE`). The container image ships it
linked with an FFmpeg that is built with GPL parts (libx264, libx265) and with
`--enable-version3`, so the program in the image is under **GPL-3.0-or-later**. See
`THIRD_PARTY_NOTICES.md`, and `THIRD_PARTY_LICENSES.md` for everything the image
ships (its own list and the licence texts are in `/usr/share/doc/` of the image).

## Prefer caller mode

When the far end can listen, configure the channel as **caller**. Only outbound
UDP is required. Use an internet-facing **listener** only with the NAT rule in
`docs/network.md`, a passphrase (AES-256 by default) and a stream-id allow-list.
`exposure=internet` refuses to start without those.

SRT is UDP and does not pass a corporate HTTP proxy.

## Build

C++20, CMake ≥ 3.24, Ninja, GCC ≥ 12 or Clang ≥ 16. The unit tests need no
media libraries. The `mxl-srt-gateway` binary needs FFmpeg (libavformat,
libavcodec, libavfilter, libswresample, libswscale) and libsrt, built with
`-DENABLE_MAXREXMITBW=ON` (without it `overhead` has no effect, warning
`srt_setopt_failed`).

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="/opt/mxl;$HOME/mxl/build/vcpkg_installed/x64-linux" \
  -DSRTGW_WITH_NMOS=ON -DNMOS_CPP_DIR=/tmp/nmos-cpp/Development
cmake --build build -j"$(nproc)"
./build/unit-tests
SRTGW_TEST_SECONDS=8 tests/integration/ci.sh ./build/mxl-srt-gateway
tests/integration/reopen.sh ./build/mxl-srt-gateway
tests/integration/reconnect.sh ./build/mxl-srt-gateway
tests/integration/caller_diag.sh ./build/mxl-srt-gateway
tests/integration/startup.sh ./build/mxl-srt-gateway
tests/integration/stop.sh ./build/mxl-srt-gateway
tests/integration/avsync.sh ./build/mxl-srt-gateway
tests/integration/egress_gaps.sh ./build/mxl-srt-gateway
tests/integration/hevc_fields.sh ./build/mxl-srt-gateway
tests/integration/nmos_state.sh ./build/mxl-srt-gateway
tests/integration/readiness.sh ./build/mxl-srt-gateway
tests/integration/sender_switch.sh ./build/mxl-srt-gateway
tests/integration/connections.sh ./build/mxl-srt-gateway
tests/integration/start_errors.sh ./build/mxl-srt-gateway
tests/integration/passphrase.sh ./build/mxl-srt-gateway
tests/integration/settings.sh ./build/mxl-srt-gateway
tests/integration/srt_limits.sh ./build/mxl-srt-gateway
tests/integration/liveness.sh ./build/mxl-srt-gateway
tests/integration/ui_slow_client.sh ./build/mxl-srt-gateway
```

Pins, recorded in `IMPLEMENTATION_PLAN.md`:

| Component | Pin |
| --- | --- |
| MXL `release/v1.1` | `218ddaa0a08c12ffe75fc475ae65aa3d9eef16d7` (`-DMXL_ENABLE_FABRICS_OFI=OFF`) |
| nmos-cpp | `fe303849527394b03bdedc8f161f377fe458bb62` |
| libsrt | `v1.5.4` (OpenSSL encryption and `ENABLE_MAXREXMITBW` in the image) |
| FFmpeg | `n7.1.5` |

`docker/Dockerfile` is the build that produces `ghcr.io/leeo86/mxl-srt-gateway`.
It is labelled `io.dmf.mxl.revision`.

## Run

Environment overrides the JSON file (`SRTGW_CONFIG_FILE`), which overrides the
defaults. Unknown environment variables are ignored. Invalid configuration
exits **78**: also a yes/no setting that is not `true`/`false`, `1`/`0`, `yes`/`no`
or `on`/`off`, an unknown `LOG_LEVEL`, and an `MXL_OUTPUT_DOMAIN_DIR` that belongs to
another domain than the `MXL_OUTPUT_DOMAIN_ID` that was set (nothing is written there).
A port that cannot be bound, or a domain that cannot be created, exits **75**. SIGTERM exits **143**. A clean run that is stopped another way
exits **0**. On SIGTERM every channel is asked to stop at once and they end in
parallel: reconnect backoffs and a caller's connect wake within 20 ms, so a
gateway with any number of channels, connected or not, exits in under a second
on the lab host (`tests/integration/stop.sh`; the Kubernetes examples give 30 s,
`terminationGracePeriodSeconds`).

State the process writes (the config file when `SRTGW_CONFIG_FILE` points
there, `routes.json` for the IS-05 connections of the receivers and `senders.json`
for the senders that NMOS switched off) lives under `STATE_DIR`
(default `/config`). Mount that directory if it must survive a restart.
SRT takes a passphrase of 10 to 80 bytes (an umlaut counts as two) and ignores another one: that link is **not
encrypted**. The UI, the API and an import refuse a new passphrase of another length (400; an import names
the channels and changes nothing). One that is already in the configuration keeps working as before, with
a warning in the log (`srt_passphrase_length`) and the UI, and the channel can still be edited. Only a channel
whose main link or enabled backup has `exposure=internet` and such a passphrase does not start, with both
links: its state is `error` with the reason (log `channel_not_started`); the other channels run. A change
that would stop a channel this way, like the switch to `exposure=internet`, gets 400.
Passphrases are stored in the config file in plain text, because that file is
the secret; they are never logged and are omitted from the API unless
`GET /api/v1/config/export?secrets=1` or `GET /api/v1/channels/:id/peer-url?secrets=1`.

| Key | Default | Meaning |
| --- | --- | --- |
| `WEB_PORT` | `8120` | UI, REST, `/livez`, `/readyz`, `/metrics`, widgets |
| `WIDGET_FRAME_ANCESTORS` | `'self'` | CSP `frame-ancestors` of the `/widget` pages; `/widgets` answers these origins with CORS. `;`, `,` or control characters exit 78 |
| `NMOS_PORT` | `3272` | IS-04/IS-05 node API. WebSocket is `NMOS_PORT`+1 |
| `SRT_PORT_RANGE` | `9000-9099` | listener ports this process may bind |
| `MXL_DOMAIN_SCAN_PATH` | `/Volumes/mxl` | parent of every domain directory, mirrors included |
| `MXL_OUTPUT_DOMAIN_DIR` | `/Volumes/mxl/srtgw-<seed>` | this function's domain, created if missing |
| `MXL_OUTPUT_DOMAIN_ID` | UUIDv5 from `NMOS_SEED` | stable domain id. An existing `domain_def.json` with a different id is not overwritten: exit 78 when this id was set, 75 when it is the default |
| `MXL_HISTORY_DURATION_MS` | `1000` | `history_duration` written when this process creates `options.json`; a whole number above 0. `MXL_HISTORY_DURATION_NS` (in ns, the name the other media functions use) and `SRTGW_HISTORY_DURATION_NS` (the old name) are the same setting; names set in the environment must agree, otherwise exit 78 |
| `MXL_CLEANUP_ON_EXIT` | `false` | on SIGTERM, delete only this function's output domain directory (not when another domain is inside it or another process still writes a flow in it) |
| `STATE_DIR` | `/config` | writable state directory |
| `SHUTDOWN_TIMEOUT_S` | `10` | bound on SIGTERM work |
| `DECODER` / `ENCODER` | `auto` | `auto`, `nvdec`/`nvenc`, or `cpu` |
| `NMOS_SEED` | `HOST_ID-srtgw` | UUIDv5 seed for the node, device, flows, senders, receivers and domain id |
| `NMOS_LABEL` | node label is `HOST_ID`, device label is `MXL SRT Gateway` | node label and device label |
| `NMOS_TAGS` | empty | JSON object of tag name to array of strings, copied onto the node and device |
| `NMOS_REGISTRY_ADDRESS` / `NMOS_REGISTRY_PORT` | empty / `3210` | Registration API. Empty address means the node does not register |
| `NMOS_QUERY_ADDRESS` | the registry address | Query API host used by `/readyz` |
| `NMOS_QUERY_PORT` | registry port + 1 | Query API port. The registry's Query WebSocket is that port + 1 (`P+2` when registration is `P`) |
| `NMOS_DNS_SD` | `false` | `false` disables DNS-SD browse and mDNS advertisement (`pri` and `highest_pri` are max int). No Avahi daemon is required |
| `NMOS_HOST_ADDRESS` | first non-loopback IPv4, looked up at every start | address announced on the node, in IS-05, and in the UI request line. Must be an IPv4 literal, not `0.0.0.0`, `127.0.0.1` or a hostname. `SRTGW_PUBLIC_IP` is the same setting |
| `SRT_PEER_URL_HOST` | empty | host name or IP in the channels' `peer_url` (the copyable `srt://` line) instead of the announced address, e.g. the node's or an edge's name when the announced address is a pod IP that nobody outside the cluster can reach. Only the peer URL uses it |
| `HOST_ID` | hostname | identity used in the default seed. It is not announced as an address |
| `LOG_LEVEL` | `info` | `error`, `warn`, `info`, `debug` or `trace` |
| `SRTGW_CONFIG_FILE` | unset | JSON file of the settings above plus `channels`. When it does not exist yet but its directory does, the gateway starts without channels (error `config_file_missing` in the log and `"config_file_missing": true` in `GET /api/v1/info`) and the first change creates it. Without the directory: exit 78 |

`LOG_LEVEL`, `SRT_PEER_URL_HOST`, `WIDGET_FRAME_ANCESTORS` and channel changes apply
at once; a change of another setting needs a restart (`restart_required` in
`GET /config`). The environment beats the file, also when it uses the older name of a
setting, and its values are not written into the file.

`PUT /api/v1/config` changes the settings it is given; `null` puts one back to its default.
`NMOS_QUERY_ADDRESS`, `NMOS_QUERY_PORT` and `MXL_OUTPUT_DOMAIN_DIR` follow the registry and
the scan path unless they are set to something else, and an `NMOS_HOST_ADDRESS` that nobody
set is looked up at every start. All other settings are written into the file with the first
save, also those that still have their default, and stay as they are then (origin FILE); so
no NMOS id and no domain id changes by itself. A change that cannot be saved gets 400 and
does not apply. What is ignored, an unknown key or a setting that the environment has, is in
`warnings` in the answer (settings, import and channels) and in the log
(`config_not_applied`).

`/readyz` is 200 once the output flows of the ingest channels exist and, if
`NMOS_REGISTRY_ADDRESS` is set, the Query API has listed this node once since the
start; before that it is 503 with a `reason`. It does not wait for SRT peers or
input flows, and a registry that is lost later does not change the code: the body
has `nmos_registered` (false and the metric 0 also without a registry, so alert on it
only where one is set) and `timing_trusted` (false when
the host's `CLOCK_TAI` is not 37 s ahead of UTC; also an error `tai_offset_wrong`
in the log at the start). `/livez` is 200 while the process answers, and 503 when a
media thread of a channel (`tx1 egress`, `rx1 ingest`: the loop that reads or writes
the MXL grains) has not moved for 10 s; the body names it, and so does the error
`media_thread_stalled` in the log. A missing input, SRT peer or registry never does
that, nor a channel that starts or stops.
`/metrics` is Prometheus text with the `mxl_srt_gateway_` prefix: per channel
state, SRT statistics, frames, frame sync, audio, decode and encode rates,
`codec_delay_ms`, `encode_latency_seconds`, `codec_info`, `failover_active`,
`mxl_flow_reopens_total` (label `reason`: `recreated`, `stalled`),
`av_resyncs_total` and `av_resync_jump_ms` (label `essence`: `video`, `audio`),
`egress_repeated_frames_total`, `egress_slate_frames_total`,
`egress_audio_silent_grains_total`, `input_missing_samples_total` (label `input`, the
egress channel: audio samples that the open MXL flow did not have in time),
`ingest_audio_underrun_samples_total`, `sender_enabled` (labels `channel`, `sender`
`video`, `audio 1`, …: 0 when the sender is off),
`audio_hold_ms`, `srt_connect_failures_total` (failed connect
attempts of a caller or rendezvous channel's main link); per process `build_info`
(labels `version`, `mxl`), `nmos_registered`, `timing_trusted`,
`process_resident_bytes`, `process_cpu_seconds`. It has no GPU gauges (1.4.2): the node's
DCGM exporter has GPU memory and NVENC/NVDEC load. Whether a channel's video
runs on NVDEC or NVENC is its status's `video_codec_hw` (`nvdec`, `nvenc`,
`none`) and the `codec_opened` log line of each decoder or encoder open, with
`fallback` saying why the CPU codec took over (`no_nvdec_decoder`,
`no_nvenc_encoder`, `cuda_unavailable`, `open_failed`).

REST, all under `/api/v1`: `GET /status`, `GET /info`, `GET /nmos`,
`GET /domains`, `GET|PUT /config`, `GET /config/export` (`?format=env`,
`?secrets=1`), `POST /config/import` (`?connections=1`), `GET|POST /channels`,
`GET|PUT|DELETE /channels/:id`, `PUT /channels/:id/matrix`,
`POST /channels/:id/route`, `GET /channels/:id/status`, `GET /channels/:id/thumbnail`,
`GET /channels/:id/peer-url` (`?secrets=1`, below),
WebSocket `/api/v1/events`. Outside it: `GET /widgets` and `GET /widget/channel-status`
(below). `GET /info` has the versions, the node label, the
announced address and the config file. `GET /domains` lists the MXL domains
under `MXL_DOMAIN_SCAN_PATH` with their flows. `egress.preset` is the x264
preset; `egress.audio_preset` picks the audio tracks (`8x-stereo-aac`,
`16ch-302m`, `5.1+stereo`, `stereo`).

The web UI on `WEB_PORT` has the tabs Dashboard (every channel with picture,
SRT statistics and meters), Channels (all channel settings, new, enable,
delete, the egress MXL source), Audio (ingest matrix, egress tracks), NMOS &
MXL, Status and Settings (origins, export, import). Edits stay drafts until
they are applied, across tab switches and reconnects. Passphrases are
write-only; only the peer URL's "With passphrase" button shows one (below).

Widgets: operator screens can frame one channel. `GET /widgets` lists the widgets as
`[{id, title, params, min_size, version}]` (`params` is a JSON schema of the
query). `GET /widget/channel-status?channel=<id>[&theme=dark|light|transparent]`
(`min_size` 360×200) shows the channel's state, whether it is listening,
calling or connected and to which peer, rate, RTT, lost and retransmitted
packets, latency, SRT buffer, dropped packets, the MXL audio meters (ingest),
errors and alarms, and a Start/Stop button (the channel's `enabled`; Stop asks
once more). The page uses the gateway's own API and posts `widget-ready` and
`widget-size` to its parent. Only the pages that `WIDGET_FRAME_ANCESTORS` names
may frame it; on the platform set it to `'self' https://designer.<fqdn>`.

On the platform, set `NMOS_HOST_ADDRESS` to the pod IP (or the node IP on a
host network), `NMOS_SEED` to `<production>-srtgw`, `NMOS_LABEL` and
`NMOS_TAGS`, `MXL_CLEANUP_ON_EXIT=true`, and mount `/Volumes/mxl` plus a
writable `/config`. `deploy/mxl-srt-gateway.yaml` is that shape. Two instances
on one node need distinct `WEB_PORT`, `NMOS_PORT` and `SRT_PORT_RANGE`.

The image is built with NVDEC, NVENC and the CUDA filters (`bwdif_cuda`,
`yadif_cuda`, `scale_cuda`). Those libraries are loaded when a device is
opened, so the process starts on a host with no GPU and stays on the CPU
codecs. To use the GPU, run it with the NVIDIA Container Toolkit
(`docker run --gpus all` or `runtimeClassName: nvidia`). The image sets
`NVIDIA_DRIVER_CAPABILITIES=compute,utility,video` so the toolkit mounts
`libcuda`, `libnvidia-encode` and `libnvcuvid`. `auto` tries NVDEC, the CUDA
filters on those frames, and NVENC, and falls back per stream when the device
or the graph cannot be opened.

On the CPU (no GPU, or `ENCODER=cpu`), egress encodes with libx264 at the
channel's `egress.preset` (default `veryfast`) and `egress.tune` (default
`zerolatency`). `egress.threads` sets libx264's thread count: 0 (default)
leaves it to x264, which takes 16 slice threads at 1080p; 4 used 22 % less
CPU at 8 × 1080p50 on the lab host and kept p95 encode latency at ≤ 10 ms
([docs/hardware.md](docs/hardware.md)). NVENC ignores it.

Ingest audio follows the video: each track is queued with its source
timestamps and plays `sync_latency_ms` after the time its PTS maps to, like the
video frames, plus the part of a grain the video frames wait for the output
grid (measured on the frames shown, about 20 frames' mean). The mapping follows the earliest video frames (the minimum over
50 frames), so frames that come late (a sender's bursts, a busy decoder) use up
`sync_latency_ms` instead of moving it; it moves by at most 1 ms per window for
a drifting source and steps only when it is off by more than
max(40 ms, `sync_latency_ms` / 2) for two windows, and the queued audio steps
with it (a step above 1 s clears the audio queues instead). The 33-bit MPEG-TS
PTS wrap every 26.5 h is undone on ingest, so it is no step. A gap in the source audio's timestamps is filled with silence where it
is. At the start the gateway drops or inserts samples until the error
is within 20 ms. After that the resampler plays the audio up to 0.5 % faster or
slower, so a drifting source or a decoder that falls behind does not click. An
error beyond `av_resync_ms` (default 40, 40–1000; a timestamp jump, a long
stall, a source restart) is stepped again at once. Audio that arrives in bursts
later than `sync_latency_ms` (FFmpeg's MPEG-TS muxer does that) is held back as
late as it arrived (at most 1 s), and released slowly, and the video waits as long (up to
80 ms): a little later, in lip sync, rather than with gaps. Once aligned, a small rise
of that hold is followed by the resampler, not by inserting silence. A rise or fall of
that hold by more than `av_resync_ms` is made only when two windows of 25
grains in a row ask for it, and then at once: one late batch of audio (what a
sender's muxer kept back while its source restarted) is not held, and a hold
that is no longer needed is dropped instead of being released over minutes.
Each such re-anchor, and each step of the video mapping, logs `av_resync`
(`channel`, `essence` `video` or `audio`, `track`, `jump_ms`: + later,
− earlier) and counts in `av_resyncs_total{channel,essence}`;
`av_resync_jump_ms{channel,essence}` is the last one's size, and the channel
status has `av_resyncs` (`video`, `audio`). `audio_offset_ms` (−1000 to 1000,
+: later) moves an ingest channel's audio against its video, for a source that
is out of lip sync; egress ignores it. In the channel status,
`audio_fifo_ms` is the queued audio and `audio_drift_ppm` the first track's
resampling correction, averaged over about a minute from 10 s after the
alignment (+: the source audio runs fast against TAI). `audio_hold_ms` is how
long the first track's audio is held back for late audio (the video waits up to
80 ms of it; beyond that the audio plays that much later than the video:
raise `sync_latency_ms` by as much).
`audio_underrun_samples` (and `ingest_audio_underrun_samples_total`) counts the
samples written as silence because the queue ran short; after the first
seconds it stays flat on a healthy source. The other thresholds
are fixed (`SPECIFICATION.md` §5.4).

`codec_delay_ms` (channel status and `mxl_srt_gateway_codec_delay_ms`) is the
video codec delay, smoothed over about 20 frames: on ingest from a packet's
arrival to its decoded (and adapted) picture, on egress from a frame into the
encoder to its packet (lookahead, B-frames, NVENC's frames in flight). The
timestamps carry it, so it adds latency, not an A/V offset.

`sync_latency_ms` (default 120, at most 2000) is how far the ingest's output
lags the source's mapped time. The ingest queues that much decoded video plus
100 ms (at least 8 frames); a queued 1080p frame takes 3–5.5 MB, so 2000 ms
at 50p holds up to about 580 MB per channel.

Egress reads each output grain's video and audio `egress.read_offset_grains`
(default 2) source frames before its time, so that the writer has finished
them, and stamps each encoded audio frame with the time of its first sample.
Its timestamps follow the output grain's TAI time: a loop that falls more than
4 grains behind continues at the current grain and leaves a gap. It waits for a
source grain at most until half a grain after the output grain's tick (the
frame's send deadline; the rest is the encoder's), and for its audio at most
until the next tick, so a source that commits late cannot make it fall behind.
A source grain that is missing, invalid or not there by then repeats the last
good frame (`egress_repeated_frames_total`); only when no good grain came for
longer than the channel's `hold_ms` (default 500, as on ingest; 0: the slate at
once) is the slate sent (`egress_slate_frames_total`, which also counts the
slate while a route waits for its flow). 500 ms is long enough that a source
under load (one late or missing grain in five) never shows the slate, short
enough that a lost source shows it within half a second, and shorter than the
1 s grain history the repeated frame is copied from. Audio the open flow does
not have by its deadline is sent as silence
(`egress_audio_silent_grains_total`): repeating audio would be heard, and the
samples keep their times.
A writer that restarts (a multiviewer, a player) deletes its flow and creates
it again under the same id. The egress checks its video and audio flows on
their own, 4 times a second, and opens a flow again when its data file is gone
or has a new inode, or when MXL reports it invalid. When the head of either
has not moved for 1 s it opens both again, once per stall. Each such reopen
logs `mxl_flow_reopen` (`reason` `recreated` or `stalled`) and counts in
`mxl_flow_reopens_total{channel,reason}`, each open logs `mxl_flow_open`. Each activation
(also of the same flow) and each channel start opens the flows in a new MXL
instance, so no reader of a deleted flow is kept. While no audio flow is open
(a source restarting, no audio route) the egress encodes silence on the grain
clock, so its audio timestamps go on and the stream never stalls.
Each audio track goes to its encoder in that encoder's sample format (SMPTE
302M: 24 bit, MP2: 16 bit). A track whose encoder does not open is left out of
the TS and logs `audio_encoder_failed`. An egress channel whose document has
neither `egress.audio_tracks` nor `egress.audio_preset` keeps the channel
default, 8 stereo AAC tracks of MXL channels 1–16 (`8x-stereo-aac`); on the
lab host those 8 encoders take about 0.9 of a core in the egress loop. Set
`audio_preset` (`stereo` is one track of channels 1–2) or the tracks.

### Loss on an egress link

A lost packet is sent again. `overhead` in a channel's `srt` (default 50) is the most that
an egress may use for that, in % of its stream's rate (video and audio bit rate and 8 % for
the muxer; a video `bitrate` of 0 or less counts as 15 Mbit/s). The UI takes 5 to 100. The
API and the file also take other values: 0 or less means the default, the others count as
they are. The stream itself is never held back. Without a limit, a link that is too small
for the stream gets it many times over, and everything else on that link suffers too. An
`overhead` of 25 in a file or an import without `"file_version": 2` is the old default and
becomes 50. SRT averages over a second, so a short burst can be above the limit. With 50 %
the picture is as good as without a limit up to 20 % loss; set 100 for a link that loses 30
%.

`max_bandwidth` (bytes/s, 0: none) limits the stream and the retransmissions together and
replaces `overhead`. It must be well above the stream's rate, because it delays big pictures.

`srt_pkt_loss_total`, `srt_pkt_retrans_total`, `srt_pkt_drop_total` and `srt_buffer_ms` of
an egress are the sender's: packets the far end reported as lost (each report counts, so
with a long round trip more than the retransmissions), packets sent again, packets given up
because they were too late, and what waits to be confirmed. When the buffer goes up to the
channel's latency, the limit is reached and the far end loses packets: the link is too
small, or `overhead` is.

## Flows and labels

The channels come from the configuration file or the UI. Each ingest writes one
`video/v210` flow in its target format and one `audio/float32` flow (48 kHz) per
audio output (default one with 16 channels); each egress has one video and one
audio receiver. All ids come from `NMOS_SEED` and the channel id, so sorting,
renaming or deleting other channels does not change them. **Another target format
is another flow id**: receivers of that flow have to be connected again.

NMOS labels are `<channel label> video` for the video sender or receiver and
`<channel label> audio` for the audio; the group hints are `<channel label>:Video`
and `<channel label>:Audio <n>`. Give each channel its own label: two channels with
the same one cannot be told apart by label. The gateway accepts it, warns in the
log (`channel_label_duplicate`) and shows it in the UI (`label_duplicate` in the status).

**A controller can switch a sender off** (IS-05 `master_enable: false`): the gateway
stops writing that flow and removes it from the output domain. The SRT input stays
connected, its status stays visible, the other senders of the channel go on, and the
sender stays in the NMOS registry with its flow id. `master_enable: true` writes the
same flow id again, with the first grain within a second. The state survives a restart
(`STATE_DIR/senders.json`) and does not change `/readyz`. The channel status has it in
`senders`, the UI shows the sender as "off by NMOS". While a channel is stopped its
senders are not active; `master_enable: true` is refused then (400, start the channel
first), `false` is kept for its next start. A scheduled activation is kept in memory
only: a scheduled "off" is lost when the gateway restarts before its time. The log has `sender_enabled` and
`sender_disabled` with the address of the client.

Shared memory per ingest and second of history (`MXL_HISTORY_DURATION_MS`): video
5.5 MB per 1080-line frame, about 280 MB at 1080p50; audio about 0.4 MB per
channel. It counts towards the memory limit of the gateway's container.

`POST /api/v1/config/import` replaces the global settings and the whole channel
list (a document without `channels` removes them), also while channels run; the
globals then need a restart. Channels that exist keep their passphrases when the
document has none.

The exported document also has `connections`: `receivers` (per egress channel the MXL
source of `video` and `audio`) and `senders_off` (per ingest channel the senders that
NMOS switched off). An import leaves the connections alone, because a source can have
moved since the export. `POST /api/v1/config/import?connections=1` (a checkbox in the UI)
sets them like the document: a receiver that is not in it is disconnected, a sender that
is not in it is on, and a connection that is the same goes on without an interruption. A
document without valid `connections` is then refused with 400 and nothing is changed.

The state of this function against the media function contract is in
[`docs/contract-conformance.md`](docs/contract-conformance.md).

## Caller failures and the peer URL

A caller (or rendezvous) channel that cannot connect says so at the default log
level. Its first failed attempt is logged at `warn`, and so is every attempt
whose reason differs from the one before. The same reason again is `debug`, so a
far end that stays away for hours costs one line. The lines are
`srt_connect_failed` (`error`, e.g. `Connection timeout`), `srt_resolve_failed`
(`host`) and `srt_rejected` (`reason` `passphrase`), each with
`failed_attempts`, the failed attempts in a row so far. When the link connects
after failed attempts, its `srt_connected` line (info) has `failed_attempts`
once. The next failure after a connect warns again.

The channel status (`GET /api/v1/status`, `GET /api/v1/channels/:id/status`)
has, for the main link:

| Field | Meaning |
| --- | --- |
| `connect_failures` | failed connect attempts since the channel started (also `srt_connect_failures_total`) |
| `last_failure` | the last one, `<event>: <detail>`, e.g. `srt_connect_failed: Connection timeout`; empty when none. It stays after a connect |
| `last_failure_at` | when, UTC, ISO 8601 with ms (`2026-01-31T12:00:00.250Z`) |
| `peer_url` | the `srt://` URL the far end opens, never with the passphrase |

`peer_url` is what the other side puts into ffplay, VLC, ffmpeg or
srt-live-transmit: a player for an egress channel, a sender for an ingest.

- **Listener channel:** `srt://<host>:<local_port>?mode=caller&latency=<ms>`,
  plus `&streamid=<id>` with the first of `accepted_streamids`. `<host>` is the
  channel's `local_address` when it is a specific address, else the announced
  address (`NMOS_HOST_ADDRESS`, the same as in the UI's request line).
  `SRT_PEER_URL_HOST` replaces both, for a pod IP or a NAT (`exposure=internet`)
  where the far end uses another address.
- **Caller channel:** the gateway calls out, so the far end must **listen**:
  `srt://0.0.0.0:<remote_port>?mode=listener&latency=<ms>`. The stream id is
  what the gateway sends, so the listener needs none.
- **Rendezvous channel:** `srt://<host>:<local_port>?mode=rendezvous&latency=<ms>`
  (`<host>` as for a listener);
  the far end must bind its local port to the channel's `remote_port`. The URL
  has no key for that: srt-live-transmit calls it `port`, FFmpeg has none (it
  binds the URL's port, so it works only when both ports are equal) and
  FFmpeg 8.1 refuses unknown keys; VLC has no rendezvous mode.

The announced address is the first non-loopback IPv4 when `NMOS_HOST_ADDRESS`
is not set. A channel without its port has an empty `peer_url`, and the UI
shows no URL row.

A stream id or passphrase with `&`, `#`, `%`, `+`, a space or `?` is
percent-encoded; VLC does not decode it, so keep such values to letters,
digits and `-._~` when VLC is the far end (VLC 3.0.17 or later reads the
query; VLC 3.0.24 or later can listen; CHANGELOG has the details). `latency` is in milliseconds, as libsrt and srt-live-transmit
read it. FFmpeg reads `latency` in microseconds, but SRT uses the larger of the
two sides' latencies, so the gateway's value still applies.

`GET /api/v1/channels/:id/peer-url` answers `{"peer_url", "passphrase_set"}`;
with `?secrets=1` the URL has `&passphrase=` (and `&pbkeylen=` when the key is
not AES-128), like the config export. The Channels tab shows the URL under the
request line with a Copy button and, for a channel with a passphrase, a "With
passphrase" button that fetches that.

## Layout

`src/` is the gateway, `web/` the Vue 3 UI embedded in the binary, `tests/`
doctest plus `tests/integration/ci.sh`, `reopen.sh`, `reconnect.sh` and `startup.sh`, `deploy/` the Kubernetes manifests and
Grafana dashboard, `docker/` the image and Compose examples.
