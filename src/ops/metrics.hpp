#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace srtgw
{
struct ChannelMetrics
{
    std::string id;
    bool egress = false;
    int state = 0;
    double srtRttMs = 0;
    std::uint64_t pktLoss = 0;
    std::uint64_t pktRetrans = 0;
    std::uint64_t pktDrop = 0;
    double bitrateBps = 0;
    double bufferMs = 0;
    int connected = 0;
    // Failed connect attempts of the main link (caller and rendezvous).
    std::uint64_t connectFailures = 0;
    std::uint64_t videoFrames = 0;
    std::uint64_t repeats = 0;
    std::uint64_t drops = 0;
    std::uint64_t flowReopensRecreated = 0;
    std::uint64_t flowReopensStalled = 0;
    std::uint64_t repeatedFrames = 0;
    std::uint64_t slateFrames = 0;
    std::uint64_t audioSilentGrains = 0;
    std::uint64_t audioMissingSamples = 0;
    std::uint64_t avResyncsVideo = 0;
    std::uint64_t avResyncsAudio = 0;
    double avResyncJumpVideoMs = 0;
    double avResyncJumpAudioMs = 0;
    double audioDriftPpm = 0;
    double audioFifoMs = 0;
    std::uint64_t audioUnderrunSamples = 0;
    double audioHoldMs = 0;
    double codecDelayMs = 0;
    std::uint64_t decodeErrors = 0;
    double decodeFps = 0;
    double encodeFps = 0;
    std::uint64_t encodeLatencyCount = 0;
    double encodeLatencySum = 0;
    std::vector<std::uint64_t> encodeLatencyBuckets;
    int failoverActive = 0;
    std::string decoder;
    std::string encoder;
    std::string sourceFormat;
    std::string targetFormat;
};

// An NMOS sender: "video", "audio 1", ... of an ingest channel, and whether its flow is written.
struct SenderMetrics
{
    std::string channel;
    std::string sender;
    bool enabled = true;
};

struct ProcessMetrics
{
    double residentBytes = 0;
    double cpuSeconds = 0;
    bool nmosRegistered = false;
    bool timingTrusted = false;
    std::vector<ChannelMetrics> channels;
    std::vector<SenderMetrics> senders;
};

std::string renderMetrics(ProcessMetrics const& metrics);
int stateCode(std::string const& name);
// The channel status's `video_codec_hw`: "nvdec" or "nvenc" when the video decoder or encoder
// in use is NVIDIA's, "none" for a CPU codec, empty before one is open.
std::string videoCodecHw(std::string const& decoder, std::string const& encoder);
} // namespace srtgw
