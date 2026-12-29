# Media function contract: conformance

Status of `mxl-srt-gateway` against the media function contract, version 1.0, requirement by requirement.

**Status:** *met* = with the evidence named; *gap* = not met or only partly; *n/a* = cannot apply, with the reason. A SHOULD that is not followed is named in its row. "Lab" is a manual run on the CPU codecs in December 2026, with a real NMOS registry where it says so. Nothing in this table was run again on a GPU for it.

Class: **gateway** (SRT to and from MXL), permanent or per production.

## Open gaps in short

| Id | Gap |
| --- | --- |
| MF-MXL-9 | configurable, but the default is 1 s (the egress repeats a frame from the source's ring; the own default is older than the contract) |
| MF-NMOS-10 | two channels can have the same label; then labels and group hints are equal too. The gateway warns and does not refuse it. Several audio outputs of one ingest share the label `<label> audio` (their group hints differ) |
| MF-HLT-4 | `/livez` and `/readyz` only read values in memory, and the web port keeps at most 256 connections. The NMOS port (nmos-cpp) has no connection limit, so many idle clients there can use up the file descriptors (not measured here) |
| MF-STA-13 | passphrases are in the configuration file, in plain text (SHOULD) |
| MF-EXP-1 | the IS-05 routes (`routes.json`) are not in the export; everything else is |
| MF-REL-8 | the release has the CHANGELOG section, digest and manifests; MXL commit and "what was tested" are not a fixed part |

## 1 About this document

| Id | Status | Evidence |
| --- | --- | --- |
| MF-CON-1 | gap | see the list of gaps above |
| MF-CON-2 | met | this table |
| MF-CON-3 | met | the deviations are named in their row |
| MF-CON-4 | met | this file, linked from the README |

## 2 Configuration

| Id | Status | Evidence |
| --- | --- | --- |
| MF-CFG-1 | met | every global setting has a variable; `SRTGW_CHANNELS_JSON` or `SRTGW_CONFIG_FILE` holds the channels |
| MF-CFG-2 | met | `loadFromSources`; unit tests "an alias in the environment beats the file" and the precedence tests |
| MF-CFG-3 | met | only known names are read |
| MF-CFG-4 | met | `main.cpp`, `config_invalid`: exit 78 with the name in the message, also for yes/no values and the log level; `tests/integration/start_errors.sh` |
| MF-CFG-5 | met | README, "Run" |
| MF-CFG-6 | met | the names of Annex A that apply are used; the history also has the names `MXL_HISTORY_DURATION_MS` and `SRTGW_HISTORY_DURATION_NS`, and names that differ end with 78 |
| MF-CFG-7 | met | passphrases are masked in logs and left out of the export without `?secrets=1` |
| MF-CFG-8 | met | no download at the start; the image starts without a network. HTTP proxies are not used |
| MF-CFG-9 | met | the environment beats the saved file, also with the older names |

## 3 MXL domains and flows

| Id | Status | Evidence |
| --- | --- | --- |
| MF-MXL-1 | met | `scanDomains` on every open; two domains with one id: `tests/integration/reopen.sh` |
| MF-MXL-2 | met | `MxlDomain` creates it |
| MF-MXL-3 | met | an output directory of another domain is not touched: exit 78 when the id was set, else 75; `start_errors.sh`, unit test |
| MF-MXL-4 | met | writers only in the own domain |
| MF-MXL-5 | met | the files are written only when they are missing; unit test |
| MF-MXL-6 | met | no IPC namespace is shared in the examples or tests |
| MF-MXL-18 | met | `mxlGarbageCollectFlows` runs only on the own output domain |
| MF-MXL-7 | met | `video/v210`, `audio/float32`; no alpha, no ancillary data |
| MF-MXL-8 | met | the flow id contains the format; README, "Flows and labels" |
| MF-MXL-9 | gap | configurable, but the default is 1 s (the egress repeats a frame from the source's ring; the own default is older than the contract) |
| MF-MXL-10 | met | README, "Flows and labels" |
| MF-MXL-11 | met | one grain (`MxlAudioWriter`), video 1 |
| MF-MXL-12 | met | `tests/integration/reopen.sh` (also two directories with one domain id and dead files, in both directions, and copied flow files), plus the lab table of the pull request that added this file |
| MF-MXL-13 | met | `egress_repeated_frames_total`, `egress_slate_frames_total`, `egress_audio_silent_grains_total`, `input_missing_samples_total`; `tests/integration/egress_gaps.sh` |
| MF-MXL-14 | met | `egress.read_offset_grains`; 4 grains more for a mirror |
| MF-MXL-15 | met | commit 218ddaa, `docker/Dockerfile` |
| MF-MXL-16 | met | the pin is in the README and in the image label |
| MF-MXL-17 | met | no change so far; the CHANGELOG is the place |

## 4 Time

| Id | Status | Evidence |
| --- | --- | --- |
| MF-TIM-1 | met | `grainIndexNow`, `grainTimeNs` |
| MF-TIM-2 | met | the output clock is TAI; the source is aligned to it (MF-CLS-5) |
| MF-TIM-3 | met | `taiOffsetValid`: log `tai_offset_wrong`, `/readyz` `timing_trusted`, metric. A wrong offset was not simulated |
| MF-TIM-4 | met | video and audio of a channel are written on the same grain; `tests/integration/avsync.sh` |
| MF-TIM-5 | met | README (`latency_ms`, `sync_latency_ms`, `read_offset_grains`), metric `codec_delay_ms` |

## 5 NMOS

| Id | Status | Evidence |
| --- | --- | --- |
| MF-NMOS-1 | met | nmos-cpp, IS-04 v1.3, IS-05, `urn:x-nmos:transport:mxl`. The AMWA test suite was not run |
| MF-NMOS-2 | met | nmos-cpp, IS-04 v1.3, IS-05, `urn:x-nmos:transport:mxl`. The AMWA test suite was not run |
| MF-NMOS-3 | met | `src/nmos/ids.cpp`; unit tests; lab: all ids equal after SIGTERM and after SIGKILL |
| MF-NMOS-4 | met | the key is the channel id; audio outputs of one ingest are numbered within their channel |
| MF-NMOS-5 | met | unit test |
| MF-NMOS-6 | met | lab, with a registry |
| MF-NMOS-7 | met | node and device; lab, with a registry |
| MF-NMOS-8 | met | `<channel label>:Video`, `:Audio <n>` |
| MF-NMOS-9 | met | README, "Flows and labels" |
| MF-NMOS-10 | gap | two channels can have the same label; then labels and group hints are equal too. The gateway warns in the log and the UI and does not refuse it. Several audio outputs of one ingest share the label `<label> audio` (their group hints differ) |
| MF-NMOS-11 | met | `tests/integration/nmos_rename.sh`. The UI does not warn (SHOULD) |
| MF-NMOS-12 | met | the ports come from the channels in the configuration file or the UI; README, "Flows and labels" |
| MF-NMOS-13 | met | README, "Run" |
| MF-NMOS-14 | met | default `false`; no Avahi in the container |
| MF-NMOS-15 | met | lab: registry stopped, started empty: the node was back after 12 s, the outputs ran on |
| MF-NMOS-16 | met | `NMOS_HOST_ADDRESS`, only an IPv4 address that is not loopback is accepted |
| MF-NMOS-17 | met | `NMOS_HOST_ADDRESS`, only an IPv4 address that is not loopback is accepted |
| MF-NMOS-18 | n/a | no public browser URL is announced |
| MF-NMOS-19 | met | `tests/integration/nmos_state.sh` |
| MF-NMOS-20 | met | nmos-cpp; `nmos_state.sh` connects this way |
| MF-NMOS-21 | met | `reopen.sh`; lab: off and on without parameters |
| MF-NMOS-22 | met | receivers: `nmos_state.sh`; a sender with `master_enable: false` stops writing and its flow is removed, also after a stop and start of the channel: `tests/integration/sender_switch.sh`. Switching the video at 2160p50 and 1 s history, and at 1080p50: no gap in the audio of the channel (lab, December 2026) |
| MF-NMOS-23 | met | accepted; state `no_signal` until the flow is there; README |
| MF-NMOS-24 | met | `STATE_DIR/routes.json` and `senders.json`; `nmos_state.sh`, `sender_switch.sh` |
| MF-NMOS-25 | met | no IS-05 client in the code |
| MF-NMOS-26 | met | receivers: `nmos_state.sh`; senders: `sender_switch.sh` |
| MF-NMOS-27 | met | answers at once in the tests; the media work is in other threads |

## 6 Network and ports

| Id | Status | Evidence |
| --- | --- | --- |
| MF-NET-1 | met | `WEB_PORT`, `NMOS_PORT` (+ 1), SRT ports per channel |
| MF-NET-2 | met | different ports and state directories; the Compose demo runs two instances |
| MF-NET-3 | met | `main.cpp` returns 75 for web, NMOS and SRT listeners |
| MF-NET-4 | met | runs without host networking; a listener needs its UDP port published |
| MF-NET-5 | met | no control listener besides the web and NMOS API |
| MF-NET-6 | n/a | no internal listener |
| MF-NET-7 | met | same origin, `wss` under HTTPS. The URLs are absolute paths, so a sub-path does not work (SHOULD) |
| MF-NET-8 | n/a | no uploads |

## 7 Health and exit codes

| Id | Status | Evidence |
| --- | --- | --- |
| MF-HLT-1 | met | 503 when the ingest or egress loop of a channel has not moved for 10 s, with its name; nothing external counts; `tests/integration/liveness.sh`. The SRT threads are not watched, because they wait for their input |
| MF-HLT-2 | met | `tests/integration/readiness.sh`. "Registered" is what the Query API says: after an unclean stop, the old entry of the same node counts until the registry drops it |
| MF-HLT-3 | met | `readiness.sh` runs without an SRT peer |
| MF-HLT-4 | gap | `/livez` and `/readyz` only read values in memory, and the web port keeps at most 256 connections. The NMOS port (nmos-cpp) has no connection limit, so many idle clients there can use up the file descriptors (not measured here); `tests/integration/ui_slow_client.sh` |
| MF-HLT-5 | met | the web server starts after the channels; there is no long start |
| MF-HLT-6 | met | 78, 75 and 143 were run; README, "Run" |

## 8 Shutdown

| Id | Status | Evidence |
| --- | --- | --- |
| MF-SHD-1 | met | `main.cpp`; lab: exit 143 after 0.5 s, node gone from the registry, domain gone |
| MF-SHD-2 | met | `removeOwnDomain` checks the id; unit test |
| MF-SHD-3 | n/a | no child processes |
| MF-SHD-4 | met | the DELETE has a timeout of 2 s |
| MF-SHD-5 | met | lab: SIGKILL and start; `tests/integration/startup.sh` |
| MF-SHD-6 | met | a stopped instance leaves nothing the next one needs |

## 9 State, library and runtime data

| Id | Status | Evidence |
| --- | --- | --- |
| MF-STA-1 | met | `STATE_DIR`; the configuration file is where `SRTGW_CONFIG_FILE` points |
| MF-STA-2 | met | only operator state |
| MF-STA-3 | met | the configuration file, `routes.json` and `senders.json`; README, "Run" |
| MF-STA-4 | met | all are read at the start |
| MF-STA-5 | met | `replaceFile`: write, fsync, rename |
| MF-STA-6 | met | the environment wins, and an address that was found on the host is not saved. The configuration file also has copies of all settings, with paths and an address that was set (SHOULD NOT) |
| MF-STA-7 | met | unknown fields are ignored, missing ones get the default. No format version (SHOULD) |
| MF-STA-8 | n/a | no library, no uploads |
| MF-STA-9 | n/a | no library, no uploads |
| MF-STA-10 | n/a | no library, no uploads |
| MF-STA-11 | met | unit test with a full device: the old file stays |
| MF-STA-12 | met | a gateway goes on with its configured channels; that is its purpose |
| MF-STA-13 | gap | passphrases are in the configuration file, in plain text (SHOULD) |

## 10 Configuration export and import

| Id | Status | Evidence |
| --- | --- | --- |
| MF-EXP-1 | gap | the IS-05 routes (`routes.json`) are not in the export; everything else is |
| MF-EXP-2 | met | unit tests: export, import, export |
| MF-EXP-3 | met | README: replaces, not refused while running |
| MF-EXP-4 | met | `?secrets=1` |
| MF-EXP-5 | n/a | no media files |

## 11 API and user interface

| Id | Status | Evidence |
| --- | --- | --- |
| MF-API-1 | met | README. No OpenAPI document |
| MF-API-2 | met | `/api/v1/events`; `ui_slow_client.sh` |
| MF-API-3 | met | state from the server; unsaved edits are local drafts |
| MF-API-4 | n/a | no token is supported |
| MF-API-5 | met | `GET /api/v1/info`, `build_info` |

## 12 Observability

| Id | Status | Evidence |
| --- | --- | --- |
| MF-OBS-1 | met | `src/ops/metrics.cpp` |
| MF-OBS-2 | met | `src/ops/metrics.cpp` |
| MF-OBS-3 | met | no metric was renamed |
| MF-OBS-4 | met | `channel`, `essence`, `reason`, codec and format names |
| MF-OBS-5 | met | `build_info` |
| MF-OBS-6 | met | `timing_trusted` |
| MF-OBS-7 | n/a | no real-time thread |
| MF-OBS-8 | met | per channel, see MF-MXL-13; `decode_errors_total`, `srt_connect_failures_total` |
| MF-OBS-11 | met | unit test |
| MF-OBS-9 | met | reads counters in memory only |
| MF-OBS-10 | met | JSON lines with a level; repeated connect failures are logged once |

## 13 Previews and monitoring

| Id | Status | Evidence |
| --- | --- | --- |
| MF-PRV-1 | n/a | no video stream and no audio in the browser, only a still picture per channel (JPEG over the API) |
| MF-PRV-2 | n/a | no video stream and no audio in the browser, only a still picture per channel (JPEG over the API) |
| MF-PRV-3 | n/a | no video stream and no audio in the browser, only a still picture per channel (JPEG over the API) |
| MF-PRV-4 | n/a | no video stream and no audio in the browser, only a still picture per channel (JPEG over the API) |
| MF-PRV-5 | n/a | no video stream and no audio in the browser, only a still picture per channel (JPEG over the API) |
| MF-PRV-6 | n/a | no video stream and no audio in the browser, only a still picture per channel (JPEG over the API) |
| MF-PRV-7 | n/a | no video stream and no audio in the browser, only a still picture per channel (JPEG over the API) |
| MF-PRV-8 | n/a | no video stream and no audio in the browser, only a still picture per channel (JPEG over the API) |

## 14 Widgets for operator screens

| Id | Status | Evidence |
| --- | --- | --- |
| MF-WID-1 | met | `GET /widgets`; unit tests |
| MF-WID-2 | met | `channel-status` |
| MF-WID-3 | met | `src/ops/widgets.cpp`; unit tests |
| MF-WID-4 | met | `src/ops/widgets.cpp`; unit tests |
| MF-WID-5 | met | `src/ops/widgets.cpp`; unit tests |
| MF-WID-6 | met | README, "Widgets" |
| MF-WID-7 | met | checked when the widget was made (1.4.0), not again for this table |
| MF-WID-8 | met | checked when the widget was made (1.4.0), not again for this table |
| MF-WID-9 | met | checked when the widget was made (1.4.0), not again for this table |
| MF-WID-10 | met | Stop asks once more |
| MF-WID-11 | met | there is no login |
| MF-WID-12 | met | no change since 1.4.0 |

## 15 Tally

| Id | Status | Evidence |
| --- | --- | --- |
| MF-TAL-1 | n/a | takes no part in tally; no MXL signal is passed through from a receiver to a sender |
| MF-TAL-2 | n/a | takes no part in tally; no MXL signal is passed through from a receiver to a sender |
| MF-TAL-3 | n/a | takes no part in tally; no MXL signal is passed through from a receiver to a sender |
| MF-TAL-4 | n/a | takes no part in tally; no MXL signal is passed through from a receiver to a sender |
| MF-TAL-5 | n/a | takes no part in tally; no MXL signal is passed through from a receiver to a sender |
| MF-TAL-6 | n/a | takes no part in tally; no MXL signal is passed through from a receiver to a sender |
| MF-TAL-7 | n/a | takes no part in tally; no MXL signal is passed through from a receiver to a sender |

## 16 Resources, real time and security

| Id | Status | Evidence |
| --- | --- | --- |
| MF-SEC-1 | met | examples run as uid 1000; no fixed uid is needed |
| MF-SEC-2 | met | image run with `--cap-drop ALL --security-opt no-new-privileges`, CPU codecs; the GPU path was not tested this way |
| MF-SEC-3 | met | image run with a read-only root and no temporary directory |
| MF-SEC-4 | n/a | an instance needs its own output domain to be writable |
| MF-SEC-5 | n/a | no uploads |
| MF-RES-1 | met | `docs/hardware.md` |
| MF-RES-2 | met | no CPU numbers; x264 and FFmpeg use the affinity mask |
| MF-RES-3 | n/a | no memory checks |
| MF-RES-4 | met | SSSE3 is detected at run time (`v210.cpp`); FFmpeg and x264 do the same |
| MF-RES-5 | met | nothing prevents it; measured on 4 CPUs of its own (`docs/hardware.md`) |
| MF-RES-6 | met | README, "Flows and labels" |
| MF-RT-1 | n/a | no real-time scheduling |
| MF-RT-2 | n/a | no real-time scheduling |
| MF-RT-3 | n/a | no real-time scheduling |
| MF-RT-4 | n/a | no real-time scheduling |
| MF-RT-5 | n/a | no real-time scheduling |
| MF-GPU-1 | met | optional; `docs/hardware.md` |
| MF-GPU-2 | met | `auto`; `video_codec_hw`, `codec_opened` with `fallback` |
| MF-GPU-3 | met | a codec that does not open falls back to the CPU; running out of GPU memory while running was not tested |
| MF-CLS-1 | met | no host networking, devices or capabilities needed; `SRT_PORT_RANGE` |
| MF-CLS-2 | met | `MXL_CLEANUP_ON_EXIT` is `false` by default; ids see MF-NMOS-3 |
| MF-CLS-3 | n/a | the external side is SRT, no NMOS |
| MF-CLS-4 | met | from the channel id and its label |
| MF-CLS-5 | met | the source timestamps are mapped to TAI; `avsync.sh`, `pts_wrap.sh` |
| MF-CLS-6 | n/a | not a replication agent |

## 17 Image, repository and release

| Id | Status | Evidence |
| --- | --- | --- |
| MF-REL-1 | met | `container.yaml` refuses a tag that exists; no moving `X.Y`, `X` or `latest` |
| MF-REL-2 | met | CHANGELOG |
| MF-REL-3 | met | `container.yaml` |
| MF-REL-4 | met | a tag runs all unit and integration tests of `ci.yaml` first; the image is built only when they pass (`container.yaml`). This path runs for the first time with the next release |
| MF-REL-5 | met | `ci.sh`, `readiness.sh`, `shutdown.sh`, `nmos_state.sh`. The removal of the own domain: unit test, `shutdown.sh` and `overlap.sh` |
| MF-REL-6 | met | README, CHANGELOG, `LICENSE`, `THIRD_PARTY_NOTICES.md`, `THIRD_PARTY_LICENSES.md`, `deploy/` |
| MF-REL-7 | met | examples use `example` names; test addresses are private ranges |
| MF-REL-8 | gap | the release has the CHANGELOG section, digest and manifests; MXL commit and "what was tested" are not a fixed part |
| MF-REL-9 | n/a | a rule for the release process, not for the repository |

## 18 What the platform provides

| Id | Status | Evidence |
| --- | --- | --- |
| MF-PLT-1 | n/a | a rule for the platform |
| MF-PLT-2 | n/a | a rule for the platform |
| MF-PLT-3 | n/a | a rule for the platform |
| MF-PLT-4 | n/a | a rule for the platform |
| MF-PLT-5 | n/a | a rule for the platform |
| MF-PLT-6 | n/a | a rule for the platform |
| MF-PLT-7 | n/a | a rule for the platform |
| MF-PLT-8 | n/a | a rule for the platform |
| MF-PLT-9 | n/a | a rule for the platform |
| MF-PLT-10 | n/a | a rule for the platform |
| MF-PLT-11 | n/a | a rule for the platform |
