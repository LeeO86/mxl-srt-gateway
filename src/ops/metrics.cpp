#include "ops/metrics.hpp"

#include "version.hpp"

#include <sstream>
#include <utility>

namespace srtgw
{
namespace
{
double const kLatencyBounds[] = {0.005, 0.01, 0.02, 0.04, 0.08, 0.16, 0.32, 0.64};

// The text format wants all samples of a metric in one group after its TYPE line.
class Families
{
public:
    std::ostringstream& of(char const* type, std::string const& name)
    {
        for (auto& family : families_)
        {
            if (family.first == name)
            {
                return family.second;
            }
        }
        families_.emplace_back(name, std::ostringstream{});
        auto& out = families_.back().second;
        // The default of 6 digits rounds a counter of seconds or bytes above a million.
        out.precision(15);
        out << "# TYPE mxl_srt_gateway_" << name << " " << type << "\n";
        return out;
    }

    void add(char const* type, std::string const& name, std::string const& labels, double value)
    {
        of(type, name) << "mxl_srt_gateway_" << name << labels << " " << value << "\n";
    }

    void add(char const* type, std::string const& name, std::string const& labels, std::uint64_t value)
    {
        of(type, name) << "mxl_srt_gateway_" << name << labels << " " << value << "\n";
    }

    [[nodiscard]] std::string text() const
    {
        std::string all;
        for (auto const& family : families_)
        {
            all += family.second.str();
        }
        return all;
    }

private:
    std::vector<std::pair<std::string, std::ostringstream>> families_;
};
} // namespace

int stateCode(std::string const& name)
{
    if (name == "connecting")
    {
        return 1;
    }
    if (name == "waiting")
    {
        return 2;
    }
    if (name == "no_signal")
    {
        return 3;
    }
    if (name == "running")
    {
        return 4;
    }
    if (name == "error")
    {
        return 5;
    }
    return 0;
}

std::string renderMetrics(ProcessMetrics const& metrics)
{
    Families out;
    for (auto const& channel : metrics.channels)
    {
        auto const& id = channel.id;
        auto const only = "{channel=\"" + id + "\"}";
        auto const with = [&id](char const* label, char const* value) {
            return "{channel=\"" + id + "\"," + label + "=\"" + value + "\"}";
        };
        out.add("gauge", "channel_state", only, static_cast<double>(channel.state));
        out.add("gauge", "srt_rtt_ms", only, channel.srtRttMs);
        out.add("counter", "srt_pkt_loss_total", only, channel.pktLoss);
        out.add("counter", "srt_pkt_retrans_total", only, channel.pktRetrans);
        out.add("counter", "srt_pkt_drop_total", only, channel.pktDrop);
        out.add("gauge", "srt_bitrate_bps", only, channel.bitrateBps);
        out.add("gauge", "srt_buffer_ms", only, channel.bufferMs);
        out.add("gauge", "srt_connected", only, static_cast<double>(channel.connected));
        out.add("counter", "srt_connect_failures_total", only, channel.connectFailures);
        out.add("counter", "video_frames_out_total", only, channel.videoFrames);
        out.add("counter", "framesync_repeats_total", only, channel.repeats);
        out.add("counter", "framesync_drops_total", only, channel.drops);
        out.add("counter", "mxl_flow_reopens_total", with("reason", "recreated"), channel.flowReopensRecreated);
        out.add("counter", "mxl_flow_reopens_total", with("reason", "stalled"), channel.flowReopensStalled);
        out.add("counter", "av_resyncs_total", with("essence", "video"), channel.avResyncsVideo);
        out.add("counter", "av_resyncs_total", with("essence", "audio"), channel.avResyncsAudio);
        out.add("gauge", "av_resync_jump_ms", with("essence", "video"), channel.avResyncJumpVideoMs);
        out.add("gauge", "av_resync_jump_ms", with("essence", "audio"), channel.avResyncJumpAudioMs);
        out.add("counter", "egress_repeated_frames_total", only, channel.repeatedFrames);
        out.add("counter", "egress_slate_frames_total", only, channel.slateFrames);
        out.add("counter", "egress_audio_silent_grains_total", only, channel.audioSilentGrains);
        if (channel.egress)
        {
            out.add("counter", "input_missing_samples_total", "{input=\"" + id + "\"}", channel.audioMissingSamples);
        }
        out.add("gauge", "audio_drift_ppm", only, channel.audioDriftPpm);
        out.add("gauge", "audio_fifo_ms", only, channel.audioFifoMs);
        out.add("counter", "ingest_audio_underrun_samples_total", only, channel.audioUnderrunSamples);
        out.add("gauge", "audio_hold_ms", only, channel.audioHoldMs);
        out.add("counter", "decode_errors_total", only, channel.decodeErrors);
        out.add("gauge", "decode_fps", only, channel.decodeFps);
        out.add("gauge", "codec_delay_ms", only, channel.codecDelayMs);
        out.add("gauge", "encode_fps", only, channel.encodeFps);
        out.add("gauge", "failover_active", only, static_cast<double>(channel.failoverActive));
        out.of("gauge", "codec_info") << "mxl_srt_gateway_codec_info{channel=\"" << id << "\",decoder=\"" << channel.decoder << "\",encoder=\"" << channel.encoder
            << "\",source=\"" << channel.sourceFormat << "\",target=\"" << channel.targetFormat << "\"} 1\n";
        auto& latency = out.of("histogram", "encode_latency_seconds");
        auto const buckets = channel.encodeLatencyBuckets.size() == 8 ? channel.encodeLatencyBuckets : std::vector<std::uint64_t>(8, 0);
        std::uint64_t cumulative = 0;
        for (std::size_t i = 0; i < 8; ++i)
        {
            cumulative += buckets[i];
            latency << "mxl_srt_gateway_encode_latency_seconds_bucket{channel=\"" << id << "\",le=\"" << kLatencyBounds[i] << "\"} " << cumulative << "\n";
        }
        latency << "mxl_srt_gateway_encode_latency_seconds_bucket{channel=\"" << id << "\",le=\"+Inf\"} " << channel.encodeLatencyCount << "\n";
        latency << "mxl_srt_gateway_encode_latency_seconds_sum{channel=\"" << id << "\"} " << channel.encodeLatencySum << "\n";
        latency << "mxl_srt_gateway_encode_latency_seconds_count{channel=\"" << id << "\"} " << channel.encodeLatencyCount << "\n";
    }
    for (auto const& sender : metrics.senders)
    {
        out.add("gauge", "sender_enabled", "{channel=\"" + sender.channel + "\",sender=\"" + sender.sender + "\"}", sender.enabled ? 1.0 : 0.0);
    }
    out.add("gauge", "nmos_registered", "", metrics.nmosRegistered ? 1.0 : 0.0);
    out.add("gauge", "timing_trusted", "", metrics.timingTrusted ? 1.0 : 0.0);
    out.add("gauge", "build_info", std::string("{version=\"") + kVersion + "\",mxl=\"" + kMxlRef + "\"}", 1.0);
    out.add("gauge", "process_resident_bytes", "", metrics.residentBytes);
    out.add("counter", "process_cpu_seconds", "", metrics.cpuSeconds);
    return "# HELP mxl_srt_gateway_channel_state Channel state 0 idle 1 connecting 2 waiting 3 no_signal 4 running 5 error\n" + out.text();
}

std::string videoCodecHw(std::string const& decoder, std::string const& encoder)
{
    if (decoder.ends_with("_cuvid"))
    {
        return "nvdec";
    }
    if (encoder.ends_with("_nvenc"))
    {
        return "nvenc";
    }
    return decoder.empty() && encoder.empty() ? "" : "none";
}
} // namespace srtgw
