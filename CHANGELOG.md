# Changelog

## [Unreleased]

## 1.8.0 (2026-12-30)

An SRT output no longer floods a link that is too small, its loss and buffer values are real, and several faults in saving the settings are fixed.

### Changes to know before the update

- **The retransmissions of an egress are limited**: at most `overhead` % of the stream's rate, 50 % by default. Before, `overhead` had no effect and there was no limit, so a link that was too small got the stream many times over. Measured with a stream of 17 Mbit/s on a link for 6: 59 Mbit/s before and 27 now at 120 ms latency, 322 before and 45 now at 1000 ms.
  - **An `overhead` of 25 in an existing configuration file becomes 50, once.** 25 was the old default, saved in every channel and without effect; with it the picture would be worse than before from about 20 % loss. Other values stay and now count. The log names the channels (`overhead_moved`). The same happens in an import of an older export.
  - The file and the export now have `"file_version": 2`. With it nothing is moved, so a 25 that you set later stays. If you write the file yourself and want 25, add this line. A file that cannot be written is moved in memory at every start. Channels in `SRTGW_CHANNELS_JSON` are not touched. 1.7.0 can still read the file.
  - For a link that loses 30 %, set 100 (channel, SRT, Packets).
  - `max_bandwidth` works as before and is then the only limit. It limits stream and retransmissions together.
  - How to see that the limit is reached: `mxl_srt_gateway_srt_buffer_ms` of the egress goes up to the channel's latency, with a long latency `srt_pkt_drop_total` goes up too, and the far end drops packets.
- **Loss, drop and buffer of an egress are now the sender's.** `srt_pkt_loss_total`, `srt_pkt_drop_total` and `srt_buffer_ms`, the status and the UI always showed 0 for an egress. An alert on these metrics can now fire for an egress too.
- **`null` in `PUT /api/v1/config` resets a setting to its default.** Before it was ignored.
- **A change that cannot be saved does not apply any more.** It got 400 before too, but was active until the restart.
- **A changed registry or scan path now takes `NMOS_QUERY_ADDRESS`, `NMOS_QUERY_PORT` and `MXL_OUTPUT_DOMAIN_DIR` with it**, unless they are set to something else. Before, the first save fixed them. A configuration file of 1.7.0 means the same at the start.

### Fixed

- Values of the environment are no longer written into the configuration file, where they stayed after the variable was removed. What an older version wrote there stays until it is changed.
- `POST /api/v1/config/import` applies `LOG_LEVEL` at once.
- `restart_required` is set only when a setting that needs a restart really changed, also after an import. `SRT_PEER_URL_HOST` and `WIDGET_FRAME_ANCESTORS` apply at once and do not need one.
- The first bytes of a new SRT connection no longer go to the demuxer of the old one. The first picture was lost with them, so a source with few IDR pictures came back late.

### New

- Keys that are not known and settings that the environment has are named in `warnings` in the answer to a change of the settings, an import or a channel, and in the log (`config_not_applied`). They are ignored as before.
- An emptied field on the Settings page goes back to the default.
- libsrt in the image is built with `ENABLE_MAXREXMITBW`; its version is the same.
- Tests `settings.sh` and `srt_limits.sh` in `tests/integration/`.

Some of these points were found while reading a public fork of this project.

## 1.7.0 (2026-12-29)

A controller can now switch a sender off and on, wrong settings end the start instead of being ignored, and `/livez` sees a media thread that hangs.

### Changes to know before the update

- **IS-05 `master_enable: false` on a sender now stops the writing.** Its MXL flow is removed from the output domain, so every reader loses it. Before, the flow was still written. The SRT input stays connected and its status visible, other senders go on, and `master_enable: true` writes the same flow id again within a second. The state survives a restart (new file `STATE_DIR/senders.json`; older versions ignore it and write all flows). A `false` for a stopped channel counts when the channel starts. A controller that has sent `false` without any effect until now takes the signal away with this version.
- **A wrong yes/no value ends the start with exit 78.** `NMOS_DNS_SD` and `MXL_CLEANUP_ON_EXIT` take `true`/`false`, `1`/`0`, `yes`/`no`, `on`/`off`. Before, a typing error counted as "no". This also applies to the configuration file.
- **`MXL_HISTORY_DURATION_NS` now works**: it is a second name of `MXL_HISTORY_DURATION_MS`, in nanoseconds. A value that was set and ignored before now takes effect when the gateway creates `options.json`. When the environment has more than one name of this setting and they differ, the start ends with exit 78.
- **The history must be a whole number above 0**, in the environment and in the configuration file. These started before and end with exit 78 now: `1000.5` and `1000ms` (counted as `1000`), `0` and negative values. Spaces around the number and a leading `+` are still accepted.
- **An output directory with another domain id ends with exit 78** when `MXL_OUTPUT_DOMAIN_ID` was set (75 before). Nothing is written there, as before. Without the setting it stays 75.
- **`/livez` answers 503 when a media thread has not moved for 10 s**, and names it in the body and in the log (`media_thread_stalled`). With a liveness probe, Kubernetes then restarts the pod. A missing input, SRT peer or registry never causes it.
- **An SRT passphrase must have 10 to 80 bytes** (an umlaut counts as two). SRT ignores another one, so such a link was never encrypted and a peer without a passphrase was accepted.
  - **A channel with `exposure=internet` and such a passphrase does not start any more.** Its state is `error` with the reason, also in the log (`channel_not_started`). The other channels run. A wrong passphrase on an enabled backup with `exposure=internet` stops the whole channel, also its main link; a wrong one on an internal link stops nothing. Set a longer passphrase at both ends before the update.
  - Other channels that have one keep running, with the warning "not encrypted" in the log (`srt_passphrase_length`), the UI and the status (`passphrase_length_wrong`). They can still be edited, but not switched to `exposure=internet` with it (400).
  - A new or changed passphrase of a wrong length gets 400. An import with one, for example of an old backup into a new gateway, is refused as a whole and names the channels.
- **No more image tags `X.Y` and `X`.** Use the full version or the digest. The existing ones stay where they are.
- **The licence texts are corrected.** The image label, README and `THIRD_PARTY_NOTICES.md` say GPL-3.0-or-later for the program in the image, because FFmpeg is built with `--enable-gpl` and `--enable-version3`; they said GPL-2.0-or-later. The build is the same as before, and the gateway's own source code stays MIT.

### New

- **The configuration export has the NMOS connections** (`connections`: the MXL source of each egress and the senders that are off). An import ignores them unless it is asked with `?connections=1` or the checkbox in the UI; then it sets them like the document.
- The GitHub release names the MXL commit and what was tested.
- Metrics `mxl_srt_gateway_sender_enabled{channel,sender}` and `mxl_srt_gateway_input_missing_samples_total{input}` (audio samples an egress did not get in time from its open flow). Existing metrics are unchanged.
- The log says who switched a sender: `sender_enabled` and `sender_disabled` with channel, sender and the address of the client.
- The channel status has `senders` (name, id, enabled) and `label_duplicate`. The UI shows a sender that is off as "off by NMOS".
- Two channels with the same label give a warning in the log (`channel_label_duplicate`) and in the UI. They are still accepted.
- `THIRD_PARTY_LICENSES.md` lists everything the image ships, and the image has the licence texts in `/usr/share/doc/`.
- A release image is built only after all unit and integration tests of its commit have passed.
- Tests `sender_switch.sh`, `connections.sh`, `start_errors.sh`, `passphrase.sh` and `liveness.sh` in `tests/integration/`.

### Fixed

- A configuration save that hangs on its volume no longer holds up the media threads, so `/livez` stays 200 and the pod is not restarted.
- An IS-05 PATCH with `null` for `mxl_domain_id` or `mxl_flow_id` on a sender now means its own domain and flow, like `auto` (BCP-007-03). Before, `/active` showed `null`.

## 1.6.0 (2026-12-28)

This version makes the egress react correctly when a source stops, moves or has its audio elsewhere, repairs the configuration import and the NMOS state, and keeps the gateway ready when the registry is lost.

### Changes to know before the update

- **`/readyz` stays 200 when the NMOS registry is lost later.** It is 200 once the output flows of the ingest channels exist and the node was registered once since the start; before that 503 with a `reason`. To see a lost registry, use the new metric `mxl_srt_gateway_nmos_registered` or the new field `nmos_registered` in the body.
- **An egress whose source stands still now shows the slate.** After two source frames without a new grain the picture counts as missing: it is repeated for `hold_ms`, then the slate is sent and the state is `no_signal`, as documented. Before, the last picture was sent as if it were live. With `hold_ms` 0 the slate also shows in a gap of a few frames.
- **A configuration file (`SRTGW_CONFIG_FILE`) that does not exist yet is no longer an error** when its directory exists: the gateway starts without channels, and the first change creates the file. It logs the error `config_file_missing`, and `GET /api/v1/info` shows it. A missing directory and a file that cannot be read or is not JSON still end with exit 78.
- **The environment now always wins over the configuration file**, also with the older names `SRTGW_PUBLIC_IP` and `SRTGW_HISTORY_DURATION_NS`. Before, a saved file could win over them.
- **A malformed HTTP request is refused with 400**, also one with a body above 1 MiB. `POST /api/v1/channels/{id}/route` with broken JSON or a value of the wrong type gets 400 and changes nothing; before it got 200.
- The server keeps at most 256 HTTP connections and closes the quietest idle one for a new one, so idle connections no longer block `/livez`, `/readyz` and the web UI. A request that is being answered is never closed.
- `MXL_CLEANUP_ON_EXIT` no longer removes an output directory with another domain inside, or one in which another process still writes a flow (`domain_cleanup_skipped`).
- The Kubernetes examples drop all capabilities.

### Fixes

- **`POST /api/v1/config/import` works again for a document with channels**; it ended the gateway. An export without secrets is accepted when a channel has `exposure=internet` and exists already, and a `null` counts as missing everywhere.
- **An egress sent silence when its audio came from another MXL domain than its video**, for example the picture of a vision mixer with the sound of an audio mixer. The audio now has its own domain. It is also sent when the video receiver is off or its flow is missing. With the video or the audio from a mirror domain, both are read 4 grains later, so the lip sync stays.
- **The slate works when the source has another raster than the target**, for example a 1080 source for a 720 output. Before, the gateway could end.
- **An egress finds a source that moved to or from this host.** When two directories have the same domain id, it takes the one where the flow is written, and looks again once a second while a flow has no new data (log `mxl_flow_moved`), for video and audio each.
- **NMOS shows the current flows and connections:**
  - after a change of the target format, the sender, its flow and its IS-05 parameters follow at once; they kept the old flow id until a restart.
  - the resources of a deleted channel go at once.
  - after a restart the receivers of an egress show their saved route, also one that was set through `POST /api/v1/channels/{id}/route`. `routes.json` has a new field `sender_id`.
  - `"auto"` in a sender activation is the sender's own flow; it cleared `mxl_flow_id`.
  - the IS-04 `subscription.active` of a sender agrees with its IS-05 `master_enable`.
- **A stopping gateway no longer removes the output domain of its replacement** when both run for a moment with the same settings. An own domain that is gone is made again (log `output_domain_lost`).
- With an SRT listener channel, a gateway whose web port was in use hung; it now ends with exit 75.
- An address found on the host is no longer saved as `NMOS_HOST_ADDRESS`, so a gateway that moves announces its new address.
- `SRT_PEER_URL_HOST` is now in the saved file and in both exports, and `NMOS_TAGS` in the `KEY=value` export.
- A full volume no longer leaves a cut-off configuration file or `routes.json`; the old file stays.
- Flow files that another tool copied are opened again every 2 s at most, not 4 times a second.
- The audio flows announce their real write size, one grain (960 samples at 50p), instead of up to 2000.
- `mxl_srt_gateway_process_cpu_seconds` was always 0.

### New

- Metrics `mxl_srt_gateway_nmos_registered`, `mxl_srt_gateway_timing_trusted` and `mxl_srt_gateway_build_info` (labels `version`, `mxl`). Every metric has its `# TYPE` line; existing names and labels are unchanged.
- The start checks that the host's `CLOCK_TAI` is 37 s ahead of UTC and logs an error (`tai_offset_wrong`) if not. `timing_trusted` in `/readyz` says the same. The gateway starts anyway.
- A `vX.Y.Z` tag also creates the GitHub release: the CHANGELOG section, the image digest and the deploy manifests. The tag must match the version in the source and in the manifests, and an existing image tag is never pushed again.
- README: flows, labels, shared memory and what an import replaces. `docs/contract-conformance.md` lists the state against the media function contract.
- Tests `readiness.sh`, `nmos_state.sh` and `overlap.sh` in `tests/integration/`, and more cases in `reopen.sh`.

## 1.5.6

### Fixes

- **A renamed channel now shows its new label in NMOS.** The NMOS resources of a channel (ingest: sources, flows, senders; egress: receivers) kept the label they had when the process started, because their ids come from the channel id and the sync only added resources that did not exist yet. The registry, controllers and anything that finds senders and receivers by label (`<label> video`, `<label> audio`) saw the old name until a restart. The sync now also updates the label and the group hint of an existing resource when they differ, with a new `version` so the registry takes the update; resources that did not change are left alone. New test `tests/integration/nmos_rename.sh`. Reported and fixed by Nico96R (#41, #42).

## 1.5.5

### Fixes

- **A slow web UI client no longer freezes the UI of everyone else or the shutdown.** The status updates (`/api/v1/events`, 4 per second) were sent to every UI client in turn, waiting for each one. One client that read slowly or not at all (a sleeping laptop, a frozen browser tab, a dropped Wi-Fi) stopped the updates for all other clients, and SIGTERM waited for it until the kubelet killed the pod. Each UI client now has its own small queue that is sent without waiting; a client more than 64 updates or 1 MiB behind is disconnected (log `ui_client_dropped` with its address) and its page reconnects. Normal HTTP replies give up after 2 s on a client that does not take them. Updates larger than 64 KB (many channels) were dropped before; they are now sent. New test `tests/integration/ui_slow_client.sh`.

## 1.5.4

### Fixes

- Joining a running HEVC 1080i stream with field pictures (one field per picture) on NVDEC: about 9 s without a picture, then 4–6 video resyncs of −1.2 to −1.7 s, 4 audio resyncs and about 550–630 drops before it ran stable (a user report, reproduced with their recording). Two causes:
  - with NVDEC the field parity comes from the HEVC parser, which knows it only once it has the stream's SPS. The first pictures after a join came without a parity and were passed on as 1920x540 pictures, so the engine briefly built a plan for 540p50 with `scale_cuda`, then the 1080i50 plan once weaving started. These pictures are now dropped until a parity is known (at most 50, then they are passed on as before: a stream of 540-line progressive pictures starts that much later; log `field_parity_unknown`). `field_weave_started` now has `waited`, the number dropped.
  - FFmpeg's CUDA filters were PTX, which the NVIDIA driver compiles the first time a process loads one: about 9 s for `scale_cuda` on an A16, with the decoder stopped meanwhile. The backlog after it made the video mapping step several times and most of its frames came too late. The filters are now built as ready-made GPU code for Turing to Blackwell (sm_75, 80, 86, 89, 90, 120) plus the PTX for other GPUs (`docker/clang-fatbin.sh`, ptxas and fatbinary of the CUDA toolkit), so they load at once. This also helps any other CUDA plan built for the first time, e.g. `bwdif_cuda` when the first interlaced stream arrives.

## 1.5.3

### Fixes

- An ingest with late source audio (see 1.5.2) still had short gaps of silence, a few in 20 s. Two causes:
  - each rise of the audio hold was inserted as silence at once (since 1.4.1). The hold shrinks by 0.5 ms per 25 grains and the next late burst raises it again, so every few seconds a gap of 50 to 400 samples (up to 973 after a sender switch). Now the silence is inserted only for the first hold (and for a rise beyond `av_resync_ms`, a resync); after that, the resampler follows a rise as it follows any other small error (at most 0.5 % slower). The video still waits for the hold at once, so the audio is up to a few ms early for a second or two after a rise instead of having a gap.
  - the queue ran short now and then: the audio's due time did not count that the writer takes a grain's audio about half a grain before the grain's time (MXL rounds the grain index to the nearest grain). The hold was 10 ms (50p) or 20 ms (25p) too short, more than its 10 ms margin at 25p. The writer now records how early it runs, and the due time takes it off.

  Measured with `tests/integration/late_audio.sh`, now at 720p50 and 720p25 (a sender with its audio 320 ms late by the mapping, then the same sender on time; 20 s after 8 s): 1.5.2 at 50p 0.09 % exact zeros, 4 runs of 71–328 samples, 92 underrun samples; at 25p 0.1–0.3 %, 30–75 underrun samples a second. Now 0 runs of 64 samples or more and no underrun with the late sender at both rates and on time at 50p, in 6 lab runs and 2 CI runs; the test now fails on any. Known: at 25p, in the first seconds after the switch to the on-time sender, a short gap is still possible (1 of 6 lab runs, 260 samples; once in CI, 0.40 % exact zeros, runs up to 1531 samples and a resync), as in 1.5.2; the test allows it there with the 1.5.2 limits. The 1080p50 sender with its video shifted 300 ms: 0.00 %, no underrun. The hold stays about the same: 365–395 ms for the late sender (1.5.2 about 370), 54–67 ms on time. Lip sync (`mxl-srt-avsync-check`, a sender with a white frame and a tone every 5 s): on time +11.3 ms at 25p and 50p (the sender's own offset), as in 1.5.2; with the video shifted 320 ms −149 ms at 25p (1.5.2 −144) and −166 ms at 50p (1.5.2 −164), within the spread of the marks (±10 ms).

## 1.5.2

### Fixes

- An ingest whose source sends its audio later than `sync_latency_ms` (against the video's PTS → TAI mapping) wrote its audio with gaps of silence, about 5 a second, while VLC played the same stream fine (a user report). The audio hold was taken from the audio's lateness only once the audio was aligned (1.4.1), but such a source never aligns without a hold: each window of 25 grains found the queue head more than 20 ms too old and dropped it. So the hold stayed 0, the queue kept only the arrival jitter, and each time it ran short the rest of the grain was silence. The lateness now counts as soon as the video mapping has started, so the hold follows it from the start (the video waits up to 80 ms of it, as before). New, to see it:
  - `audio_underrun_samples` in the channel status and `mxl_srt_gateway_ingest_audio_underrun_samples_total{channel}`: samples the writer padded with silence because a track's queue was short (summed over the tracks; some at the start and after a resync are normal);
  - `audio_hold_ms` in the channel status and the `mxl_srt_gateway_audio_hold_ms{channel}` gauge: the first track's hold. Above 80 ms the audio plays that much later than the video; raise `sync_latency_ms` by as much.

  Measured on the lab host (CPU decode, sync latency 120, an ffmpeg sender with H.264 + a continuous 1 kHz AAC tone, its video PTS shifted 300 ms after the DTS so that the audio is 300 ms late by the mapping; 27 s of the MXL audio after 3 s):
  - 1080p50, 12 Mbit/s: 1.5.1 11.8 % exact zeros, 3.8 runs a second (320 to 3840 samples, multiples of 64); now 0.07 %, the underrun counter flat after the start, hold 288–290 ms. The few runs left (8 in 27 s, 39–232 samples) are rises of the hold, which are inserted as silence at once by design;
  - the same sender without the shift: 0 % in both.
  - `tests/integration/late_audio.sh` (720p50, the video shifted 320 ms, 20 s after 5 s, then the same sender on time): 1.5.1 8.5 % exact zeros; now 0.06–0.11 % in 6 runs (one in CI), longest run 394 samples (817 and 973 in two CI runs, after the switch to the on-time sender), 0–92 underrun samples in 20 s (1.5.1: about 80 000), hold 360–379 ms. The test allows less than 1 %, runs below 1920 samples and fewer than 1920 underrun samples.
  - The queue still runs short by a few ms now and then: rarely at 50p (above), more at 25p (30–75 underrun samples a second, 0.1–0.3 % exact zeros; 1.5.1: 8.9 %).
- HEVC 1080i coded as one field per picture (a user report: a Haivision Makito X4 sends 1080i25 as 1920×540 pictures at 50/s) did not work. FFmpeg's decoders give each field as its own picture. On the CPU the field order flipped with every picture, so the adapter was rebuilt for every picture (1600 `adapter_configured` in 20 s) and the channel showed no signal; on NVDEC each field was taken as a 540p50 picture and scaled into a letterboxed 1080 picture at half the vertical resolution. The ingest now weaves the fields back into frames, right after the decoder: two fields of opposite parity, one field period apart, make one frame (the first field's timestamp), so the source is 1080i25 (shown as `1080i50`) with one field order. A 1080i25 target needs no adaptation; a 1080p50 target is deinterlaced as usual. The parity comes from the decoder's field flag on the CPU and from the stream's picture timing SEI (FFmpeg's HEVC parser) on NVDEC, where the fields are woven on the GPU. Frames start on the top field; `source_scan=bff` starts them on the bottom field and `source_scan=progressive` turns weaving off. A field without its partner (a lost field, a stream that starts on a bottom field) is dropped. Only HEVC pictures of 540 or 288 rows are woven; other streams are unchanged. Tested with `tests/integration/hevc_fields.sh` (x265 field pictures of a moving bar, 1080i25 and 1080p50 targets): CPU and NVDEC `1080i50` source, the adapter set up once, 24–25 frames/s on 1080i25 and 48–50 on 1080p50, no drops, each MXL field grain one field and the bar 16 pixels on per grain. H.264 1080i25 and progressive HEVC run as in 1.5.1.
- A warning `adapter_rebuilds` (at most once a minute) when a channel's adapter is rebuilt more than 10 times in 10 s: a source whose format flips from picture to picture.

## 1.5.1

### Features

- `SRT_PEER_URL_HOST` (default empty): the host name or IP in the channels' `peer_url` (status, the UI's copyable line and `GET /api/v1/channels/:id/peer-url`) instead of `local_address` and the announced address. In a pod the announced address is the pod IP, which nobody outside the cluster can reach; set this to the node's or an edge's address. A caller channel's URL (`srt://0.0.0.0:…?mode=listener`) does not change. Nothing else uses it (NMOS, IS-05 and the request line keep `NMOS_HOST_ADDRESS`).

## 1.5.0

### Features

- A caller channel whose far end is not there is now visible at the default log level. Until 1.4.7 a caller's failed connect attempts (`srt_connect_failed`, e.g. `Connection timeout`) were logged only at `debug`, so a caller that never connected was silent at `info` and needed `LOG_LEVEL=debug` to see why. Now:
  - the first failed attempt after a start or a connect is logged at `warn`, and so is each attempt whose reason differs from the last one (`srt_connect_failed` with `error`, `srt_resolve_failed` with `host`, `srt_rejected` with `reason` `passphrase`); the same reason again stays at `debug`. `failed_attempts` is the number of failed attempts in a row;
  - the recovery is logged once: the `srt_connected` line after failed attempts has `failed_attempts`;
  - the channel status has `connect_failures` (failed attempts since the channel started), `last_failure` (`<event>: <detail>`, e.g. `srt_connect_failed: Connection timeout`) and `last_failure_at` (UTC, ISO 8601), for the main link, and the Channels tab shows them;
  - `/metrics` has `mxl_srt_gateway_srt_connect_failures_total{channel}`.
- Each channel has a copyable `srt://` URL for its far end: `peer_url` in the channel status and a line with a Copy button in the Channels tab. For a listener channel it is what a player (egress) or a sender (ingest) calls: `srt://<host>:<port>?mode=caller&latency=<ms>[&streamid=<first accepted id>]`. For a caller channel the far end must listen: `srt://0.0.0.0:<remote_port>?mode=listener&latency=<ms>`. For a rendezvous channel: `srt://<host>:<local_port>?mode=rendezvous&latency=<ms>`, and the far end binds the channel's `remote_port` (no URL key for that works in every player). A channel without its port has no URL. The host is the listener's `local_address` when it is a specific address, else the announced address (`NMOS_HOST_ADDRESS`, or the first non-loopback IPv4). The status never has the passphrase. A channel with a passphrase has a "With passphrase" button in the UI, which reads `GET /api/v1/channels/:id/peer-url?secrets=1` (the URL with `passphrase=`, and `pbkeylen=` when the key is not AES-128), the same opt-in as `GET /api/v1/config/export?secrets=1`. Tested with `tests/integration/caller_diag.sh`.

### Players and the peer URL

Which query parameters of the peer URL each player reads (checked in the players' sources, not all of it tested here):

- **VLC 3.0.0–3.0.16:** reads no query parameters; set `--latency`, `--passphrase` and `--key-length` as options instead. Caller only.
- **VLC 3.0.17–3.0.23:** reads `latency` (ms), `passphrase`, `streamid`, `mode`, `key-length` (not `pbkeylen`; a receiver takes the key length from the sender, so that does no harm). Caller only, so it opens a listener channel's URL but cannot be the far end of a caller channel.
- **VLC 3.0.24 and 4.0 (development):** as 3.0.17, plus listener mode with `?mode=listener`, so it can also be the far end of a caller channel.
- **VLC, every version:** query values are not percent-decoded. A stream id or passphrase with `&`, `#`, `%`, `+`, a space or `?` does not work in VLC.
- **FFmpeg / ffplay:** `mode`, `passphrase`, `pbkeylen` and `streamid` (since 4.1). `latency` is in **microseconds**, so `latency=120` asks for 0.12 ms; SRT uses the larger latency of the two sides, so the gateway's value still applies. Percent-decoded values since 7.0 (before that only `+` was a space). Since 8.1 an unknown parameter is an error; the peer URL has only parameters FFmpeg knows.
- **srt-live-transmit:** every SRT option by its name (`latency` in ms, `passphrase`, `pbkeylen`, `streamid`, `mode`); values are percent-decoded since libsrt 1.5.4.

Tested in `tests/integration/caller_diag.sh` with srt-live-transmit 1.5.3 (as the listener of a caller channel and as the player of a listener channel, both with the passphrase URL) and ffprobe 6.1 (the listener channel's URL).

## 1.4.7

### Fixes

- An ingest ran out of memory 26.5 h after its source started (seen in operation: OOMKilled at its 4 GiB limit, flat at about 196 MiB until the last minute). The MPEG-TS PTS is 33 bits at 90 kHz and wraps to 0 after 2^33 / 90 000 s = 26.51 h. FFmpeg's demuxer undoes that only for a stream that started more than 60 s into the range; a source that starts at 0, such as the gateway's own egress, wrapped as is. The ingest's PTS mapping then stepped by 26.5 h (`av_resync` video `jump_ms` 95443718), and the audio writer put that step as silence before each audio queue: 4.6 × 10⁹ samples, about 18 GB per channel. Now:
  - the ingest undoes the wrap on every packet's PTS and DTS (a value more than half the range below the last one has wrapped), so the wrap is no step at all;
  - a video mapping step above 1 s clears the audio queues instead of shifting them (a source restart or a timestamp jump); up to 1 s they move with the video as before;
  - the audio aligner holds at most 1 s, however late the audio is stamped.
  Measured with `tests/integration/pts_wrap.sh` (720p25 x264 + AAC over SRT into one ingest): a source that starts 4 s before the wrap ran in 1.4.6 and runs now (peak RSS 152 MiB, no step); a source that starts at 0 and jumps to 4 s before the wrap in the same connection killed 1.4.6 at the wrap (`jump_ms` 95443671, killed at the 3 GiB test limit) and runs now (peak 162 MiB, grains and audio written after the wrap).
- The Compose and Kubernetes examples use the `1.4.7` image.

## 1.4.6

### Fixes

- An ingest played its audio up to half a grain early or late against its video, for good: −4.6…−5.1 ms on a test loop (x264 + AAC 15 Mbit/s, SRT latency 120, sync latency 120; audio index shift 475.0–475.4 ms, video 480; 72 of 200 analyzer events at the warn limit). It lined each audio queue up at its mapped time + `sync_latency_ms` + half a grain, "like the frame the synchroniser shows". But the synchroniser shows a frame on the first output grain at or after its mapped time + `sync_latency_ms`, so the frame waits a fixed part of a grain: the phase of the PTS mapping (which follows the earliest frames) against the grain grid, anywhere from 0 to a grain and the same for as long as the mapping holds. The audio now waits that phase, measured on each newly shown frame (`VideoPhase`, smoothed over about 20 frames, a change beyond 5 ms taken at once). It was not the AAC encoder delay (FFmpeg's encoder and decoder carry its 1024 samples of priming in the timestamps) nor the aligner's margin. Measured with `tests/integration/avsync.sh` (MXL writer → egress H.264 + AAC → SRT → ingest, AV offset of the ingest's MXL output): 720p25 loop 1.4.5 +6.1…+8.2 ms (phase 12.5–13 ms, so +20 − 13), now +0.4…+1.1 ms; 720p50 loop 1.4.5 +6.2…+6.7 ms, now +0.6…+0.8 ms; with only the egress or only the ingest at 50p 1.4.5 −3.5…−4.6 ms, now +0.5…+1.0 ms.

- An egress whose MXL source missed a grain (not written, written invalid, or committed after the egress's wait) sent its slate for that output frame, so a source under load put slate frames between real ones (seen in operation: an AV-sync analyzer behind SRT lost about 3 of 4 events, slates inside its flash and QR windows). It waited up to 40 ms for the sync group and 40 ms per field grain, more than a 50p frame, so a source that committed late could also make it fall more than 4 grains behind and skip output grains. Now:
  - a missing, invalid or late source grain repeats the last good frame; the slate is sent only when no good grain came for longer than the channel's `hold_ms` (default 500 ms, as on ingest; 0 keeps the old behaviour). 500 ms rides out a source that misses one grain in five, shows a real loss within half a second, and is shorter than the 1 s grain history the repeated frame is copied from (it is copied once, when the first grain after it fails);
  - the waits end at the frame's send deadline, half a grain after its tick (the audio at the next tick), so a late source costs a repeat, never a skipped grain.
  - Audio was and stays silence for samples the open flow does not have in time (repeating audio would be heard); it is now counted.
  Measured with `tests/integration/egress_gaps.sh` (720p25 MXL writer, 20 % of its video grains skipped, invalid or 120 ms late; egress H.264 + AAC → SRT → ingest; 42 s, AV marks of 3 white frames and a tone every 5 s): 1.4.5 9 marks, 0 whole, 198 slate frames at the ingest; now 8 of 8 whole, 0 slate frames, 200 repeated frames, AV +7…+8 ms. With the egress at 1080p50 (veryfast): 1.4.5 1 of 10 whole, 192 slate frames; now 8 of 8, 0. With 60 % bad grains: 1.4.5 0 of 8 whole, 523 slate frames; now no slate frame (5 of 7 marks whole; the others the source itself lengthened). No output grain was skipped on the lab host in either version (25.2 and 50.5 frames/s), so the fall-behind itself was not reproduced here.

- A gateway with two or more egress channels did not stop on SIGTERM: it hung until Kubernetes killed it after the grace period (30 s in the examples; on the lab host still running after 90 s, also in 1.4.5). The channels were stopped one after another while holding the channel manager's lock, and an egress asks `route()`, which takes that lock, on every grain: the second egress blocked there while the first was being stopped, and was never told to stop. The channels are now taken out under the lock and stopped outside it, all asked at once so they end in parallel; a channel removed or changed at run time is stopped outside the lock too (the same deadlock could hit an egress there). Also in the stop path:
  - `interruptSrt()` releases the listeners' epolls; a listener waiting in `acceptOne` then polled the released epoll again and again (about 20 000 "EID INVALID" lines) until its channel was stopped. It now gives up on any epoll error but the timeout;
  - the reconnect backoff of egress and ingest links (up to 10 s) slept through a stop; it now wakes within 20 ms;
  - a caller's `srt_connect` blocked for the connect timeout (3 s) when its far end was not there; it now connects without blocking and gives up on a stop. A wrong passphrase on a caller is now logged as `srt_rejected` with `reason` `passphrase` (from SRT's reject reason; 1.4.5 logged only `srt_connect_failed`, "connection rejected");
  - after a complete shutdown the process ends without the exit-time destructors: with Ubuntu's libsrt 1.5.3 (gnutls, as in CI) SRT's own static teardown crashed, so a SIGTERM exited 139 instead of 143 once any SRT channel had run (the image's SRT 1.5.4 exited 143). `srt_cleanup()` now runs explicitly at the end of the shutdown.
  Measured with `tests/integration/stop.sh` (3 egress and 3 ingest channels: connected, an idle listener, callers backing off; SIGTERM after 3, 9 and 16 s): 1.4.5 still running 5 s after the SIGTERM in the first round; now exit 143 in 0.3–0.4 s each round, at most 2 "EID INVALID" lines (a wait in flight when its epoll went).

### Added

- `tests/integration/avsync.sh` also checks the loop's own AV offset (within 2 ms of 0) and a 720p50 loop; `mxl-srt-flow-writer` writes 720p50 with `SRTGW_WRITER_RATE=50`.
- Metrics `mxl_srt_gateway_egress_repeated_frames_total{channel}`, `mxl_srt_gateway_egress_slate_frames_total{channel}` (slate sent while routed) and `mxl_srt_gateway_egress_audio_silent_grains_total{channel}`; the channel status has `repeated_frames`, `slate_frames` and `audio_silent_grains`. The egress form in the UI has `hold_ms` ("Repeat the last frame for ms").
- `tests/integration/egress_gaps.sh` (in CI). `mxl-srt-flow-writer … marks [miss-percent] [late-ms]` skips, invalidates or delays that share of its video grains; its marks are now 3 white frames. `mxl-srt-avsync-check … [run-frames]` checks each mark's white run and counts the slate frames around it.
- `tests/integration/stop.sh` (in CI).

### Notes for the platform

- After the update the loop's AV offset should read about 0 ms (within about 1 ms) instead of −5 ms; a channel with an `audio_offset_ms` set to correct that should have it set back to 0.
- An egress with a source that misses grains now shows repeated frames instead of slate frames: watch `egress_repeated_frames_total`; `egress_slate_frames_total` rises only on a real loss (over `hold_ms`), or while a route waits for its flow.
- The Compose and Kubernetes examples use the `1.4.6` image.

## 1.4.5

### Fixes

- After the source of an egress → SRT → ingest loop restarted (an MXL generator whose flows were re-created, timestamps going on on TAI), the ingest played its audio about 1.8 s behind the video, and that error shrank by only about 60 ms a minute (seen in operation: `audio_index_shift` 2362 ms against 476 ms before, video 560 against 480; back after about 35 minutes). Causes:
  - ingest: the audio aligner holds the audio as late as the latest audio of a 25-grain window arrived, so that a sender's bursts play late rather than with gaps, and releases that hold by at most 0.5 ms per window (0.1 % at 50p, the slew rate seen). One late batch was enough to raise the hold to 1.2–1.8 s, and the aligner then steered the audio to it (the video waits at most 80 ms of it: the 560 ms). Now a rise or a fall of the hold by more than `av_resync_ms` is made only when two windows in a row ask for it, then at once: one late batch is not held, and a hold no longer needed is dropped at once instead of over minutes;
  - ingest: an audio error up to 100 ms was slewed at 0.5 % (up to 20 s); the step threshold is now the channel's `av_resync_ms` (default 40 ms, 40–1000), so an error beyond it (a restart left the queue 93 ms short in the lab) is stepped at once and only drift is slewed;
  - egress: while its audio flow was not open (the source restarting, about 1.5 s), it sent no audio at all. FFmpeg's interleaver then held the video back (the SRT stream stopped), and the TS muxer kept the last audio packet until the audio came back, so that audio arrived that much late — the batch above. The egress now encodes silence while no audio flow is open, as the specification says, so its audio timestamps go on and the stream does not stall.
  Measured with `tests/integration/avsync.sh` (720p25, H.264 + AAC, CPU codecs, the MXL writer behind the egress stopped for 1.5 s and started again; AV offset of the ingest's MXL output): 1.4.4 +6 ms before, then +1165, +1190, +1215, +1240 ms at 6, 11, 16 and 21 s after the restart (still rising toward the hold; in a container run of the 1.4.4 image the audio queue went from 180 ms to 1530 ms and stayed there); now +6 ms before and +5.9, +5.3, +7.1, +5.9 ms from 2.5 s after. Each fix alone also passes: the ingest fix with the 1.4.4 egress one resync (`jump_ms` −102) and +9.0 ms at 5.9 s; the egress fix with the 1.4.4 ingest +6.3 ms at 4.8 s. An ffmpeg sender restarted with a new PTS base was and stays within the about ±40 ms its own offset varies by from one connection to the next.

### Added

- Ingest channel setting `av_resync_ms` (default 40, 40–1000), also in the UI ("Resync audio beyond ms").
- Log line `av_resync` (warn; `channel`, `essence` `video` or `audio`, `track`, `jump_ms`: + later, − earlier) for each re-anchor of the audio and each step of the video's PTS mapping. Metrics `mxl_srt_gateway_av_resyncs_total{channel,essence}` and `mxl_srt_gateway_av_resync_jump_ms{channel,essence}` (the last one's size); the channel status has `av_resyncs` (`video`, `audio`). Grafana panel "AV resyncs".
- `tests/integration/avsync.sh` (in CI), with the tool `mxl-srt-avsync-check` (AV marks on an MXL video and audio flow); `mxl-srt-flow-writer` takes `marks` as a sixth argument (a white frame and a 100 ms tone every 5 s of TAI).

### Notes for the platform

- An audio error beyond 40 ms is now stepped (a short gap or silence) instead of slewed. A source whose audio arrives in bursts that vary by more than that may see more `av_resync` lines; raise `av_resync_ms` for it.
- New dashboard inputs: `mxl_srt_gateway_av_resyncs_total{channel,essence}`, `mxl_srt_gateway_av_resync_jump_ms{channel,essence}`, log event `av_resync`.
- The Compose and Kubernetes examples use the `1.4.5` image.

## 1.4.4

### Fixes

- At start an ingest could fail with `video flow writer failed for <flow>` (state `error`; libmxl: `Failed to create flow: Could not open shared memory segment: No such file or directory`) when its output flow was left in the domain by the last run (seen at a first 1.4.3 start: one of 6 flows). The new writer finds the old, unlocked flow and opens it; the supervisor's garbage collection of the output domain, every 400 ms and also right after the channels are launched, deleted that flow between the writer finding it and locking it. This race was there since 1.0, not from 1.4.3's own MXL instances (egress readers never garbage-collect). Flow writers are now created under a lock that the garbage collection also takes, and a failed create is retried once after 100 ms (`mxl_flow_writer_retry`, warn). Measured with `tests/integration/startup.sh` (8 ingest and 2 egress channels, killed and started 50 times on the same domain): 1.4.3 32 of 50 starts failed; now 0 of 50, and no retry was needed.

### Added

- `tests/integration/startup.sh` (in CI).
- The Compose and Kubernetes examples use the `1.4.4` image.

## 1.4.3

### Fixes

- An egress kept reading a flow that its writer had deleted and created again under the same id (a multiviewer restart): it sent one frame and then only repeats (seen in operation: `video_frames_out` 2543, `framesync_repeats` 2542; `/proc/<pid>/maps` had all 11 mappings of the flow `(deleted)`), and neither a new IS-05 activation of the same flow nor a channel restart helped. Causes: the egress opened a flow only when its id changed, and never closed its readers when it stopped; MXL shares one reader per flow id within an instance, and all egress channels shared one instance per domain, so every later open of that flow got the leaked reader on the deleted files back. Now:
  - the egress checks its video and audio flows on their own every 250 ms and opens a flow again when its `data` file is gone or has another device/inode than at open, or when MXL reports `MXL_ERR_FLOW_INVALID`. When the head of either has not moved for 1 s (a flow re-created under the same inode, or a paused writer), it opens both again, once per stall. A missing flow is retried every 200 ms (an audio flow too, which was opened only together with the video before);
  - each activation (also of the same flow id) and each channel start opens the flows in a new MXL instance of its own, and the readers are closed when the channel stops or its route is deactivated.
  Measured with `tests/integration/reopen.sh` (720p25, CPU encoder, writer restarted under the egress): 1.4.2 50 repeats in 50 frames after the restart; now 0 in 50, audio back at −20.0 dBFS, no `(deleted)` mapping left; the same after a re-activation, after an IS-05 deactivation and activation with the writer restarted in between (1.4.2 kept the deleted flow mapped after the deactivation), and after a channel restart.
- An ingest wrote no picture or sound any more after its SRT source dropped and came back (seen in operation, a caller to a restreamer that a codec publishes to: `srt_connected` again, 2.2 Mbit/s arriving, but `decode_fps` 0, "audio pid 34 missing", only filler; a pod restart helped). Causes:
  - the demuxer reads the SRT bytes through a custom FFmpeg AVIO callback, which returned `AVERROR(EAGAIN)` when no byte came for 200 ms. FFmpeg's AVIOContext keeps that error and its EOF flag and never calls the callback again, so after any such gap (a reconnect, or a pause of the source) `av_read_frame` returned EAGAIN forever, in a busy loop. The callback now waits for bytes and never returns EAGAIN;
  - a new SRT connection went on in the old demuxer and decoders. Now every new connection drops the bytes left from the old one and starts the demuxer and decoders again (`srt_stream_restart`), so new PIDs, a new PTS/PCR base or another format are probed from scratch; a stream that cannot be opened is retried and logged (`ingest_probe_failed` with the reason, at most every 5 s);
  - a listener did not accept a caller that came while its last connection was still up (a sender killed without an SRT shutdown is noticed only after SRT's 5 s idle timeout), not even after that connection ended: SRT tells only the epolls that hold the listener at that moment, and the gateway made a new epoll each time. Every listener (ingest and egress) now keeps one epoll. On an ingest listener, when the connected peer has sent nothing for 1 s and another caller waits, that caller is accepted and checked (passphrase, `peer_allow`, `accepted_streamids`, rate limit); only if it passes does it replace the peer (`srt_peer_replaced`), otherwise it is rejected as `second_peer` and the peer stays. A caller that comes while the peer is silent for less than 1 s waits instead of being rejected, so a sender that restarts fast is not counted against its rate limit. An egress listener does not replace its peer.
  - after a failover or failback the demuxer went on with the other link's stream, starting with up to 2 MB that link had queued while it was not read. A switch now drops those bytes and starts the demuxer again (`srt_stream_restart` with `reason` `switch`; a reconnect has `reason` `reconnect`).
  - after a demuxer restart the pictures were numbered from 0 again while the writer still held higher numbers, which showed the slate for about 160–320 ms. The numbering now goes on across restarts.
  - A lost SRT link logs `srt_disconnected` (`channel`, `link`, `peer`), and the ingest's SRT statistics (`srt_bitrate_bps`, RTT, buffer) read 0 while it is down instead of the last values.
  Measured with `tests/integration/reconnect.sh` (sender killed and restarted): 1.4.2 after the first restart `no_signal`, `decode_fps` 0.8, audio missing; now every restart decodes again within 6 s with the tone on the meters: caller with a new PTS base, with HEVC 1080p25 on other PIDs; listener with a caller from another port and a new PTS base, and with 1080p50; a backup link after a failover (another format). A caller with the wrong `streamid` that arrives after 1 s of silence is rejected and the peer stays (the previous commit on this branch let it replace the peer).

### Added

- Log lines `mxl_flow_open` (`channel`, `reason` `activation`, `recreated` or `stalled`, `video`, `audio`) on each open of an egress's flows and `mxl_flow_reopen` (warn) when the egress drops a re-created or stalled flow.
- Metric `mxl_srt_gateway_mxl_flow_reopens_total{channel,reason}`, `reason` `recreated` or `stalled`: egress readers opened again because their flow was re-created or its head stalled.
- `tests/integration/reconnect.sh` (in CI). Log lines `srt_disconnected`, `srt_stream_restart`, `srt_peer_replaced`, `ingest_probe_failed`.
- `tests/integration/reopen.sh` (in CI). `mxl-srt-flow-writer` takes the audio flow id as a fifth argument, writes on the grain clock, stops on SIGTERM (deleting its flows) and pauses or resumes on SIGUSR1. The test also checks that a steady flow is not reopened in 10 s and that a paused writer costs exactly one stall reopen.
- A second peer turned away by an access check while it tried to take over a silent peer is logged as `srt_rejected` with `reason` `second_peer` and the failed check in `check` (`streamid`, `peer_allow`, `rate_limit`, `passphrase`).
- Grafana panel "MXL flow reopens" (`increase(mxl_srt_gateway_mxl_flow_reopens_total[5m])` by channel and reason).
- The Compose and Kubernetes examples use the `1.4.3` image.

### Notes for the platform

- A failback (and a failover) now always re-probes the stream and restarts the decoders: expect a short hold (the last picture, then the new link's first decoded frame, typically under a second) instead of the old link's stream continuing in the old demuxer.
- A caller that fails the access checks while trying to replace a silent peer is rejected as `second_peer` (see `check` for which check); the peer stays.
- New dashboard inputs: `mxl_srt_gateway_mxl_flow_reopens_total{channel,reason}` (`reason` `recreated` or `stalled`), and the log events `mxl_flow_open`, `mxl_flow_reopen`, `srt_disconnected`, `srt_stream_restart` (`reason` `reconnect` or `switch`), `srt_peer_replaced`, `ingest_probe_failed`. `srt_bitrate_bps`, `srt_rtt_ms` and `srt_buffer_ms` read 0 while an ingest link is down.

## 1.4.2

### Removed

- GPU gauges `mxl_srt_gateway_nvenc_sessions`, `mxl_srt_gateway_nvdec_sessions` and `mxl_srt_gateway_gpu_memory_bytes`, with their rows in the UI's Status tab and the Grafana panel "GPU sessions", because each read exec'd `nvidia-smi` (at most every 2 s, on a `/metrics` scrape), which starts NVML from scratch and adds GSP management load on a busy GPU. An RTX A4000 hung twice with GSP RPC timeouts (Xid 119, then Xid 154), both times with an `nvidia-smi` among the first RPCs to time out. Use the node's DCGM exporter for GPU memory, NVENC/NVDEC utilisation, temperature and clocks. Nothing in the gateway runs `nvidia-smi` or NVML any more. Measured on the lab host (test player → egress with NVENC → SRT → ingest with NVDEC, both on one A16 GPU; both `/metrics` scraped every second for 30 s; every `execve` on the host traced with its cgroup): 1.4.1 ran `nvidia-smi` 30 times in the two containers (and `/bin/sh` 30 times); 1.4.2 started no process at all. The loop ran at 50 fps with 0 errors.

### Added

- Each open of a video decoder or encoder logs one info line, `codec_opened`, with `channel`, `direction`, `codec`, `hw` (`nvdec`, `nvenc` or `none`) and `fallback`: why the NVIDIA codec was wanted but the CPU codes the video (`no_nvdec_decoder`, `no_nvenc_encoder`, `cuda_unavailable`, `open_failed`), empty otherwise. It replaces the ingest's `nvdec_unavailable` and `nvdec_fallback` lines; the egress logged no codec before.
- The channel status has `video_codec_hw`: `nvdec`, `nvenc` or `none`, empty until the codec opens.
- The Compose and Kubernetes examples use the `1.4.2` image.

## 1.4.1

### Fixes

Measured on the lab host (1080p50, the egress with NVENC; the player's 1 kHz tone at −18 dBFS).

- An egress SMPTE 302M track was missing from the TS, so the far end got no audio. FFmpeg's `s302m` encoder is marked experimental and did not open, and nothing was logged; it also takes 32-bit integers, and the egress copied its float samples into every encoder as they were. The same copy into MP2's 16-bit samples overran the frame: an egress with an MP2 track crashed at start (exit 139, `malloc(): unsorted double linked list corrupted`). Opus tracks were missing too (the image's FFmpeg has no libopus, and its own Opus encoder is experimental). Each track is now converted to its encoder's sample format (float, or integers at full scale, clipped), FFmpeg's experimental encoders are allowed, and an encoder that does not open logs `audio_encoder_failed` with the codec and the reason. Measured (egress → FFmpeg SRT listener, 10 s, decoded by FFmpeg):
  - 302M: 1.4.0 no audio stream; now a 2 ch and an 8 ch `s302m` stream, 24 bit, 1000.00 Hz at −18.0 dBFS peak on every channel, −122.8 dB residual after a sine fit;
  - MP2: 1.4.0 crash; now 1000.00 Hz at −18.1 dBFS (−65 dB residual). Opus: 1.4.0 no stream; now 1000.00 Hz at −17.8 dBFS;
  - the same egress into an ingest (`audio_preset` `302m-16`): both 302M tracks decoded, 1000.01 Hz at −18.0 dBFS, no silences or clicks in 20 s.
- With `egress.mux` `cbr` the mux rate counted a 302M track as 0 bit/s. It now adds each encoder's own rate (302M: 48000 × channels × 28 bit/s, 2.69 Mbit/s for stereo, 10.75 Mbit/s for 8 channels).
- The A/V offset of the SRT loop (egress → SRT → ingest) moved under CPU load: −173…+33 ms with one −1033 ms outlier in the 1.3.2 release check. Three causes:
  - an egress loop that falls more than 4 grains behind jumps to the current grain, but its video was stamped with a frame counter, so the stream's clock ran slow by every skipped grain. Its timestamps now follow the output grain's TAI time: skipped grains leave a gap;
  - the ingest mapped source time to TAI with the mean arrival of the frames. It followed that clock and every burst of late frames, and the video moved at once while the audio could follow at 0.5 %. The mapping now follows the earliest frames (the minimum over 50 frames): late frames use up `sync_latency_ms` instead of moving it; it moves by at most 1 ms per window for a drifting source and steps only when it is off by more than max(40 ms, `sync_latency_ms` / 2) for two windows, and the queued audio steps with it at once;
  - while audio was missing from the source, the ingest took the short queue as late audio and held the audio back by up to the gap (up to 113 ms on the lab), released by 1 ms/s, while the video stayed on time. The hold now comes from how late the audio actually arrives for its due time; a rise is inserted at once and the video waits as long (up to 80 ms), so a source that sends its audio late costs latency, not lip sync. A gap in the source audio's timestamps is filled with silence where it is.
  - The egress also encoded a thumbnail on every grain of the first 40 ms of each second, several when its loop had fallen behind. It is once a second now.

  Measured on the lab host (test player → egress with NVENC → SRT → ingest with CPU decode; load = 2 busy loops on each of the egress's or the ingest's 4 CPUs; 5 pattern pauses per phase; + = audio late). The video is shown in 20 ms steps, so a run lands anywhere within ±10 ms:

  | Phase | 1.4.0, one AAC track | 1.4.1, one AAC track |
  | --- | --- | --- |
  | idle | +5…+6 ms | −10…+11 ms |
  | load on the egress | +6…+7 ms | −11…+11 ms |
  | idle again | +5…+6 ms | −11…+10 ms |
  | load on the ingest | +5…+6 ms | −10…+12 ms |

  With one track the 1.4.0 egress keeps up and the loop was already stable; the swing needs an egress that falls behind, as the bench's 8 AAC tracks did (next entry): that egress skipped 13 % of its grains idle and up to half under load, so some pattern pauses lost their flash or beep and are left out:

  | Phase | 1.4.0, 8 AAC tracks | 1.4.1, 8 AAC tracks |
  | --- | --- | --- |
  | idle | −114…+116 ms, sliding | +3…+11 ms |
  | load on the egress | no flash or beep found | 0…+25 ms, one beep −77 ms |
  | idle again | +852…+992 ms | −5…+13 ms |
  | load on the ingest | +773…+935 ms | −6…+4 ms, one −26 ms |
- An egress channel whose document has neither `egress.audio_tracks` nor `egress.audio_preset` keeps the channel default of 8 stereo AAC tracks (`8x-stereo-aac`). Their encoders take about 0.9 of a core on the lab host, and such an egress skipped grains there even idle (the loop bench used that config). Not changed; documented in the README.
- The Compose and Kubernetes examples use the `1.4.1` image.

### Added

- `codec_delay_ms` per channel (channel status, metric `mxl_srt_gateway_codec_delay_ms`): the video codec delay, averaged over about 20 frames. Ingest: from a packet's arrival to its decoded (and adapted) picture. Egress: from a frame into the encoder to its packet (lookahead, B-frames, NVENC's frames in flight). The timestamps carry these delays, so they add latency and do not move lip sync; nothing is compensated. Measured on the lab host, loop idle, one stereo track:
  | Path (egress → ingest) | egress `codec_delay_ms` | ingest `codec_delay_ms` | loop latency (video) | loop A/V |
  | --- | --- | --- | --- | --- |
  | NVENC p4/ull → CPU decode (default) | 41 ms | 3 ms | 460–480 ms | −11…+10 ms |
  | x264 `zerolatency` → CPU decode | 5.5 ms | 2.6 ms | 480 ms | −7…−4 ms |
  | NVENC → NVDEC | 41 ms | 81 ms | 540–560 ms | −10…+11 ms |
  | NVENC with 2 B-frames → CPU decode | 164 ms | 25 ms | 620 ms | −11…+9 ms |
  | NVENC → CPU decode, 302M instead of AAC | 41 ms | 3 ms | 440 ms | +7…+8 ms |
  The −40…−60 ms idle offset that 1.3.1 reported was the egress reading its audio two grains ahead, fixed in 1.3.2. The "+21 ms AAC priming" of 1.3.2 is how FFmpeg's command-line tool times decoded AAC (MP2 +10, AC-3 +5): GStreamer's decoders put AAC, MP2, AC-3 and 302M of the same channels at the same time, and the gateway's own ingest measures AAC within 10 ms of 302M.

## 1.4.0

Operator-screen widgets, as in mxl-webrtc-monitor 1.3.0, mxl-replay 1.4.0 and mxl-color-corrector 1.1.0 (`SPECIFICATION.md` §7.1):

- `GET /widgets` lists one widget, `channel-status` (`channel`: a configured channel id, required; `min_size` 360×200). GET only (405 otherwise). It answers CORS only for an `Origin` that `WIDGET_FRAME_ANCESTORS` lists, with `Vary: Origin`.
- `GET /widget/channel-status?channel=<id>[&theme=dark|light|transparent]` is one channel without the app around it, on the gateway's own API: name, direction, state, listening or calling until a peer is connected and then the peer, backup or second destination on air, source and target format, rate, RTT, lost and retransmitted packets, configured latency, SRT buffer, dropped packets, the MXL audio meters (ingest), errors and alarms, and Start/Stop (the channel's `enabled`; Stop asks once more). An unknown channel or theme answers 400, an unknown widget 404.
- New setting `WIDGET_FRAME_ANCESTORS` (default `'self'`): the widget pages' `Content-Security-Policy: frame-ancestors`. They send no `X-Frame-Options`. `;`, `,` or control characters are refused (exit 78, or 400 from `PUT /api/v1/config`).
- The page posts `{type: "widget-ready"}` and `{type: "widget-size", w, h}` to the page that frames it.
- A 405 answer now carries the reason `Method Not Allowed` (it said `OK`).
- The Compose and Kubernetes examples use the `1.4.0` image.

## 1.3.2

### Fixes

Measured on the lab host (1080p50; egress with NVENC on 4 CPUs, ingest with CPU decode on 4 others; load = 2 busy loops on each egress CPU).

- Egress read its audio at the output grain while its video came `read_offset_grains` (default 2) grains earlier, so the audio left 40 ms early, and each read waited up to 20 ms for samples still being written. On a busy host the loop then fell behind and skipped grains, and a read that timed out sent silence. The audio is now read at the same offset as the video. Each AAC frame was also stamped with its grain's start rather than its first sample, up to 20 ms later and not continuous (FFmpeg reported non-monotonic timestamps). It now carries its first sample's time. Measured:
  - egress drops: 1.3.1 0.3–1.0/s idle and 2.3–3.0/s under load; now 0 in both;
  - the egress's own A/V timing in its MPEG-TS against the test player's pattern: 1.3.1 audio −59…−40 ms (early); now 0 ms in 7 of 8 runs (one at −20 ms, one grain). FFmpeg's own AAC encode → MPEG-TS → decode chain adds +21 ms (its 1024-sample priming; MP2 +10, AC-3 +5), the same with an ideal FFmpeg source; that is not included above.
- `MxlAudioReader::read` dropped the second part of a slice that wraps the ring and left up to a grain of zeros in the egress audio once per ring (every 2.005 s on the test player's flow). Both parts are copied now. Steady tone through egress → SRT → ingest, 60 s each: 1.3.1 79 silences (1.96 s) idle and 77 (4.28 s) under load; now none and no clicks.
- `audio_offset_ms` was accepted but not applied. As `SPECIFICATION.md` §5.4 says, it now corrects a source's lip sync on ingest: + plays the audio later, − earlier, −1000 to 1000 ms. Egress ignores it. The UI has the field under the frame sync settings.
- The ingest frame queue held 8 frames, about 150 ms at 50p, so a `sync_latency_ms` much above the 120 ms default never found a frame old enough: with 300 ms the channel stayed on the slate (`no_signal`). The queue now holds `sync_latency_ms` + 100 ms of frames, at least 8. `sync_latency_ms` must be 0–2000, which keeps the queue bounded (2000 ms at 1080p50: about 105 frames, up to about 580 MB). With 300 ms: 1.3.1 `no_signal`; now `running`, the loop's A/V offset −1…+19 ms (video quantised to 20 ms).
- `audio_drift_ppm` carried the correction after the start-up step for minutes. The first 10 s after an alignment are no longer counted. FFmpeg source with no real drift, every 15 s for 150 s: 1.3.1 249, 228, 188, 145, 129, 83, 68, 72, 19, 41 ppm; now 8, 7, −1, −2, 13, 12, −1, −4, 1, 12 ppm.
- The Compose and Kubernetes examples use the `1.3.2` image.

## 1.3.1

### Fixes

- Ingest audio was written to MXL up to about a second later than the matching video. The audio FIFO kept whatever piled up while the stream started (stream probing, slate time), often 0.6–1.1 s, and nothing brought it back to the 120 ms target: the soxr resampler ignores `swr_set_compensation`, and the hard trim only started 1 s above the target. The audio queue now keeps the source timestamps, and the writer lines it up with the video's PTS-to-TAI mapping, judged on the mean error over 25 grains:
  - at the start it drops the older samples or inserts silence until the error is within 20 ms;
  - after that the resampler plays the audio up to 0.5 % faster or slower (error / 2 s), so a drifting source or a decoder that falls behind is followed without a click;
  - an error beyond 100 ms (a timestamp jump, a long stall) is stepped again;
  - audio that arrives in bursts later than `sync_latency_ms` (FFmpeg's MPEG-TS muxer does that) is held as late as the queue needs to never run dry, and released by 0.5 ms per 25 grains.

  Without video, the queue is held at `sync_latency_ms`. Measured on the lab host (1080p50, CPU decode, the ingest on 4 CPUs; + = audio late):
  - FFmpeg SRT source, flash and beep with the same PTS: 1.2.1 and 1.3.0 +961…+972 ms, now +35…+48 ms (its audio arrives in bursts, see above);
  - egress → SRT → ingest loop with the mxl-test-player A/V sync pattern, the egress's audio read fixed in a lab build (the 1.3.x egress sends its audio 40 ms early and skips grains on a busy host; open points in `IMPLEMENTATION_PLAN.md`): 1.3.0 +857…+877 ms, now −69…+34 ms;
  - 1 kHz tone through the ingest, counted for silences and phase jumps: a steady FFmpeg source stays clean idle and with 1, 2 and 4 busy loops on each ingest CPU; on the bursty FFmpeg source, two 55 s runs of the first 1.3.1 draft (20 ms steps) had 17 silences (112 ms) and 1 click, and 46 silences (295 ms) and 7 clicks; this release 3 silences (12 ms) and none.
- The ingest resamples with libswresample's own engine and 64-tap filters instead of soxr, which has no drift compensation. It always runs, also 48 → 48 kHz: flat within 0.001 dB up to 21 kHz; a tone resampled at a non-rational ratio leaves −95 to −108 dB.
- A track whose queue held less than a grain was read past its end into the MXL audio (values up to 10³⁷ on the lab after an audio gap). The channel map now reads only the queued frames and fills the rest with silence.
- `audio_drift_ppm` was the FIFO level error × 10⁶ (8,000,000 at a 1 s FIFO). It is now the first track's resampling correction (samples dropped + or inserted − per sample written, in ppm), averaged over about a minute: the source audio clock against TAI. Steps are re-alignments and not counted; right after a start it still shows the start-up correction.
- The Compose and Kubernetes examples use the `1.3.1` image.

## 1.3.0

- New web UI in the look of the other LeeO86 media functions (mxl-webrtc-monitor, mxl-test-player, mxl-replay, mxl-multiviewer, mxl-st2110-gateway, mxl-browser-source): header with the node label, channel counts, running, waiting, failed, alarm, registration and connection pills and the versions; banners for a lost API, lost live updates, a needed restart and an action's result or error; tabs in the URL hash; light and dark theme. Every API function has a control:
  - **Dashboard**: every channel with its state, picture (about once a second), source and target format, SRT peer, RTT, rate, lost/retransmitted/dropped packets, buffer, decoder or encoder, frame sync repeats and drops, audio FIFO, MXL audio meters, alarms and errors, backup or second destination on air.
  - **Channels**: every channel setting as a draft with Apply and Revert; only that channel restarts. Label, enabled; SRT mode (caller, listener, rendezvous), remote host and port, local address and port, latency, connect timeout, stream ID or accepted stream IDs, exposure, key length, passphrase (write-only, *Remove the passphrase*), allowed peers, payload size, overhead, max bandwidth; the ingest backup input (failover, failback, which input is on air) or the egress second destination; decoder or encoder override, program and PID selection, codec, bitrate, GOP, B-frames, x264 preset, tune and threads, NVENC preset and tuning, MPEG-TS service, provider, program number, PIDs, PCR and mux, MXL read offset; output raster, scan, rate, field order, aspect, scaler, deinterlacer, source scan; frame sync latency, hold and loss picture. New ingest and egress channels, enable/disable, delete (asks once more). Checks before Apply (port range, caller target, passphrase length, internet rules, interlaced rasters, HEVC interlaced, taken IDs). Next to it the live status, the address line for the far end or the network team (copy), and the MXL side: the ingest's output flows, or the egress source with a picker over the flows on the host.
  - **Audio**: the ingest matrix (decoded track channels to MXL channels, presets, gain and mute per MXL channel, channel count, meters, decoded tracks with PID, codec, layout, language, missing) and the egress tracks (presets, MXL channel per slot, codec, layout, language, bitrate, gain, mute, PID). It was a dialog.
  - **NMOS & MXL**: node, device, address, registry and Query API, registration, DNS-SD, seed, links to the raw IS-04 and IS-05 resources; every sender, flow and receiver with its channel state and, for receivers, the routed flow, domain and `master_enable`; every MXL domain on the host with its flows.
  - **Status**: `/livez`, `/readyz` with its parts, restart required, versions (gateway, MXL, nmos-cpp, libsrt, FFmpeg), memory, NVDEC/NVENC sessions and GPU memory from `/metrics`, and per channel the SRT, codec, frame sync and audio numbers.
  - **Settings**: every setting with its value and origin (ENV, FILE, DEFAULT) and whether it needs a restart; a save sends only the changed keys. Export as JSON or `KEY=value` (copy, download), the JSON with passphrases as a download only; import a JSON document or `KEY=value` lines from a file or pasted text.
  - Edits are drafts in the page: tab switches, status pushes and WebSocket reconnects keep them. Passphrases are never shown; the API still only says `passphrase_set`.
- API additions (backwards compatible): `GET /api/v1/info` (version, MXL, nmos-cpp, libsrt and FFmpeg refs, node label, announced address, config file). `GET /api/v1/domains` (every MXL domain under `MXL_DOMAIN_SCAN_PATH` with label, path, mirror, whether it is this gateway's, and its flows with label, format, media type, size, rate or channel count). `egress.audio_preset` selects the egress audio preset.

### Fixes

- An egress channel's audio tracks were replaced by one stereo AAC track whenever its document carried `egress.preset` (the x264 preset), and every saved channel does: at each start from `SRTGW_CONFIG_FILE`, on every channel `PUT` with the whole document (the 1.2 UI sent that), and on import. `egress.preset` was read as the audio preset as well. It is the x264 preset only now; an audio preset name there still selects the tracks, and `egress.audio_preset` (or `egress_preset` on `PUT /channels/:id/matrix`) is the audio preset.
- `PUT /api/v1/config` and a `KEY=value` import dropped the environment: the saved values replaced environment ones in the running configuration and every origin became FILE. The environment keeps precedence now; a JSON import keeps it as well.
- `PUT /api/v1/config` set `restart_required` for keys whose value did not change (the 1.2 UI sent ten keys on every save) and for a change it then rejected. It is set only for a changed value that is accepted; LOG_LEVEL never needs it.
- A decoded track's `layout` stayed `0ch` when the stream did not tell the channel count before the first frame (AAC in MPEG-TS). The audio matrix then offered two rows per track, so channels 3–6 of a 5.1 track could not be routed. The layout now comes from the decoded frames.
- The Compose and Kubernetes examples use the `1.3.0` image.

## 1.2.1

- A new output `domain_def.json` carries `description` and `tags`, as BCP-007-03 requires (`id`, `label`, `description`, `tags`). The gateway wrote only `id` and `label`, and mxl-st2110-gateway 1.0.2 skipped such domains. An existing file is still not rewritten.

## 1.2.0

Measured on the lab host without a GPU ([docs/hardware.md](docs/hardware.md), 1080p50, H.264 15 Mbit/s `veryfast`, egress into ingest on the same host): one channel now keeps real time on the CPU (1.1.2: 46.6 fps encode, 36 fps decode), and 8 channels run with no frame-sync repeat or drop at 1.9 / 6.8 cores with `threads: 4`. 1.1.2 did not keep 4 channels (41.7 fps, 3.4 / 8.4 cores). On the GPU, 8 channels take 1.6 / 1.3 cores instead of 2.5 / 2.2. Interlaced MXL flows (one field per grain) work now.

- v210 rows are padded to 128 bytes (48 pixels), as MXL and FFmpeg lay them out. Before, widths that are not a multiple of 48 got the wrong row size: a 1280×720 egress only ever sent its loss slate, and the 720p ingest slate and black picture were sheared (GPU path included).
- CPU ingest: when nothing needs adapting, the writer packs the decoded 4:2:0 picture to v210 straight into the MXL grain (SSSE3). Before, swscale converted it to 10-bit 4:2:2, FFmpeg's v210 encoder packed it into a new buffer per frame, and the writer copied that into the grain.
- CPU egress: the grain is read in place and converted straight to the 4:2:0 frame x264 takes (SSSE3, one frame reused). Before, every frame copied the grain and the slate, then went through FFmpeg's v210 decoder and swscale.
- The new conversions use the GPU kernels' arithmetic (4:2:0 to 4:2:2: chroma 3:1 from the two nearest rows; 4:2:2 to 4:2:0: mean of two rows; within the field when interlaced), so the CPU and GPU paths give the same picture. Unit tests compare both directions byte for byte with a transcription of the kernels, with and without SSSE3.
- `egress.threads` sets libx264's thread count (default 0: x264's own choice, 16 slice threads at 1080p with `zerolatency`). With 4, 8 × 1080p50 `veryfast` took 22 % less egress CPU on the lab host and p95 encode latency stayed ≤ 10 ms.
- The ingest's packed pictures (GPU path and adapted CPU path) come from a pool instead of a new allocation per frame; egress reads grains in place on the GPU path too.
- Interlaced MXL flows: MXL doubles an interlaced flow's declared `grain_rate` and each grain holds one field. Ingest now writes frame k as grains 2k (first field: the top one when `tff`) and 2k + 1; egress weaves frame k from those two grains. Before, ingest wrote half a frame into each field grain and a 1080i egress only ever sent its slate. Checked on the lab with black top and white bottom fields through ingest → egress → ingest, CPU and GPU.
- Interlaced egress tells libx264 the field order on every frame; the stream said bottom field first before.
- Egress takes the source grain `read_offset_grains` before the output grain's time (MXL grains are indexed by time) instead of the newest grain minus the offset; it still follows a source that runs later than that. The newest grain moved between n−1 and n depending on whether the writer's commit came just before or after the egress tick: with 1.1.2, 4–10 repeat/drop pairs per channel in 45 s on the lab, now 0.

## 1.1.2

- A busy `NMOS_PORT` or `NMOS_PORT`+1 exits 75 again within a second. 1.1.1 noticed the failed listener only after nmos-cpp had started, and stopping that server hung: on the lab host the process neither exited nor served (killed after 9 minutes). The ports are now bound and released once before the node starts. The CI test passed with 1.1.1; the lab host showed the hang.

## 1.1.1

- A busy `NMOS_PORT` exits 75, like a busy web port. nmos-cpp swallows listener errors, so the gateway now checks that it really listens on the port after the node started (`/proc/net/tcp{,6}` and its own sockets), as the ST 2110 gateway does. Before, it ran on without IS-04/IS-05; a start error it did see was only logged (`nmos_start_failed`).

## 1.1.0

Measured on the lab A16 ([docs/hardware.md](docs/hardware.md)): 8 channels through egress and ingest now keep 50 fps with no frame-sync repeat or drop, at 2.2 / 2.5 cores instead of 7.4 / 7.8; 16 ingest channels take 6.7 cores instead of 21.9.

- NVDEC ingest: when every adaptation step runs on CUDA, or none is needed, the decoded frame stays on the GPU and is packed to v210 there; only the packed picture is downloaded. Before, each frame was downloaded as 4:2:0, converted to 10-bit 4:2:2 and packed to v210 on the CPU.
- NVENC egress: v210 becomes an NV12 CUDA frame on the GPU when the raster needs no adaptation; otherwise the CPU-adapted frame is uploaded as NV12. Before, NVENC got CPU frames in yuv420p.
- All channels share the GPU's primary CUDA context instead of one context per connection.
- The GPU copies go through a per-thread page-locked buffer; from or into pageable memory they ran at about half the link rate.
- The v210 encoder and decoder contexts are kept per thread instead of being opened for every frame, and the ingest writer shares each decoded picture instead of copying it per output grain.
- The kernels are compiled to PTX by Clang (like FFmpeg's `--enable-cuda-llvm` filters) and loaded through the driver at runtime. Without clang or the ffnvcodec headers at build time, or without a driver at runtime, the CPU path is used; a failed GPU conversion logs `gpu_v210_failed` or `gpu_nv12_failed` and the channel continues on the CPU.

## 1.0.1

- An ingest channel that fell more than the frame queue (8 frames) behind
  the decoder wrote the loss slate forever while it reported `running`, and
  counted a frame-sync drop on every grain. It now jumps to the newest frame.
- The device is re-registered only when its sender or receiver list changes,
  with a new version. Before, it was sent every 500 ms with the old version and
  the registry answered 400 each time.
- The process raises its open-file soft limit to the hard limit at start. Each
  MXL flow keeps a descriptor per grain, and with Docker's default of 1024 the
  CUDA device of about the 13th ingest channel failed to open (silent CPU
  fallback).
- The SIGTERM DELETE of the node used `/resource/node/<id>`; the Registration
  API path is `/resource/nodes/<id>` (nmos-cpp answered 404).

## 1.0.0

Stable settings and API contract for the MXL platform. A later breaking change
needs 2.0.0.

- `NMOS_HOST_ADDRESS` is the address announced to NMOS, IS-05 and the UI.
  `SRTGW_PUBLIC_IP` is the same setting.
- `NMOS_LABEL` and `NMOS_TAGS` set the node and device label and tags.
  `NMOS_SEED` still derives every id.
- `NMOS_QUERY_ADDRESS` defaults to the registry address.
  `NMOS_QUERY_PORT` defaults to the registration port plus one.
  `NMOS_DNS_SD=false` (the default) does not browse or advertise with mDNS.
- `/readyz` stays 503 until the Query API lists the node when a registry is set.
- SIGTERM deletes the node from the Registration API, and with
  `MXL_CLEANUP_ON_EXIT=true` removes only this function's output domain.
  The exit code is 143. `SHUTDOWN_TIMEOUT_S` defaults to 10.
- `MXL_HISTORY_DURATION_MS` sets the domain history. `SRTGW_HISTORY_DURATION_NS`
  still works.
- IS-05 activations are stored in `STATE_DIR/routes.json` (default `/config`).
- `GET /api/v1/config/export` omits passphrases unless `secrets=1`.
  An import that omits a passphrase keeps the one already stored.
  Passphrases live in the config file and are not logged.
- An existing `domain_def.json` with a different id is not overwritten.
- The image is published as `git-<sha7>` and `nightly-dev` from `main`, and as
  `X.Y.Z`, `X.Y` and `X` from a `vX.Y.Z` tag. Version tags are not moved.
