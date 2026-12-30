#pragma once

#include "media/format.hpp"
#include "media/matrix.hpp"
#include "srt/access.hpp"
#include "util/jsonutil.hpp"

#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace srtgw
{
struct ConfigError : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

struct SrtEndpointConfig
{
    std::string mode = "listener";
    std::string localAddress;
    int localPort = 0;
    std::string remoteHost;
    int remotePort = 0;
    int latencyMs = 200;
    std::string passphrase;
    int pbkeylen = 0;
    std::string streamId;
    std::vector<std::string> acceptedStreamIds;
    std::int64_t maxBandwidth = 0;
    int overhead = 50; // % of an egress's rate, for retransmissions
    int payloadSize = 1316;
    int connectTimeoutMs = 3000;
    std::vector<std::string> peerAllow;
    std::string exposure = "internal";
};

struct BackupConfig
{
    bool enabled = false;
    SrtEndpointConfig endpoint;
    int failoverMs = 1000;
    int failbackMs = 5000;
    std::string force = "auto";
};

struct ProgramSelect
{
    std::string select = "first";
    int number = 0;
    std::string serviceName;
    int videoPid = 0;
    std::vector<int> audioPids;
};

struct EgressSettings
{
    std::string codec = "h264";
    int bitrate = 15000000;
    double gopSeconds = 1.0;
    int bframes = 0;
    std::string profile = "high";
    std::string level = "4.2";
    std::string preset = "veryfast";
    std::string tune = "zerolatency";
    int threads = 0; // libx264 threads; 0 = x264's own choice
    std::string nvencPreset = "p4";
    std::string nvencTune = "ull";
    std::vector<EgressAudioTrack> audioTracks;
    std::string serviceName = "SRTGW";
    std::string provider = "mxl-srt-gateway";
    int programNumber = 1;
    int pcrMs = 40;
    std::string mux = "cbr";
    int pmtPid = 4096;
    int videoPid = 256;
    int readOffsetGrains = 2;
};

struct ChannelConfig
{
    std::string id;
    std::string label;
    std::string direction = "ingest";
    bool enabled = true;
    SrtEndpointConfig srt;
    BackupConfig backup;
    ProgramSelect program;
    VideoFormat target;
    std::string sourceScan = "auto";
    std::string deinterlacer = "bwdif";
    std::string scale = "bicubic";
    std::string aspect = "letterbox";
    int syncLatencyMs = 120;
    int holdMs = 500;
    std::string lossMode = "slate";
    double audioOffsetMs = 0.0;
    // Ingest: an audio error beyond this (against the video's timeline) is re-anchored at once
    // instead of slewed (SPECIFICATION.md §5.4).
    int avResyncMs = 40;
    std::vector<AudioOutput> audioOutputs;
    std::string decoder;
    std::string encoder;
    EgressSettings egress;
    // Filled from the process host address when a pipeline starts. Not part of the saved channel document.
    std::string announceAddress;
};

struct Config
{
    std::string hostId;
    std::string mxlDomainScanPath = "/Volumes/mxl";
    std::string mxlOutputDomainDir;
    std::string mxlOutputDomainId;
    std::string decoder = "auto";
    std::string encoder = "auto";
    int srtPortMin = 9000;
    int srtPortMax = 9099;
    std::string nmosRegistryAddress;
    int nmosRegistryPort = 3210;
    std::string nmosQueryAddress;
    int nmosQueryPort = 3211;
    bool nmosDnsSd = false;
    int nmosPort = 3272;
    std::string nmosSeed;
    std::string nmosLabel;
    std::string nmosTagsJson;
    int webPort = 8120;
    // CSP frame-ancestors of the widget pages; /widgets answers CORS for these origins.
    std::string widgetFrameAncestors = "'self'";
    std::string logLevel = "info";
    // Address announced to NMOS, the UI and remote SRT callers.
    // NMOS_HOST_ADDRESS, or SRTGW_PUBLIC_IP when that is unset.
    std::string hostAddress;
    // SRT_PEER_URL_HOST: host in the peer URLs (status, UI) instead of the channel's or the
    // announced address, e.g. a node or edge name outside a pod network. Empty: not used.
    std::string peerUrlHost;
    std::int64_t historyDurationNs = 1000000000;
    std::string stateDir = "/config";
    int shutdownTimeoutS = 10;
    bool cleanupOnExit = false;
    std::string configFile;
    std::vector<ChannelConfig> channels;
};

enum class ValueOrigin
{
    Default,
    File,
    Env,
};

struct LoadedConfig
{
    Config config;
    std::map<std::string, ValueOrigin> origin;
    bool restartRequired = false;
    // The environment loadFromSources was given (without SRTGW_CHANNELS_JSON), so a reload keeps its precedence.
    std::map<std::string, std::string> env;
    // The settings loadFromSources was given from the file. A setting that the environment has now
    // stays in the file as it was.
    std::map<std::string, std::string> file;
};

ChannelConfig defaultIngest(std::string const& id, int port);
ChannelConfig defaultEgress(std::string const& id);

LoadedConfig loadFromSources(std::map<std::string, std::string> const& fileValues, std::string const& channelsJsonFromFile,
    std::map<std::string, std::string> const& envValues);
std::map<std::string, std::string> environmentValues();
// The version of the saved file and the export (`file_version`); 1.7.0 and older wrote none.
inline constexpr int kFileVersion = 2;
// Until 1.7.0 `overhead` had no effect, and the default of then, 25, was saved in every channel. In a
// document without `file_version` a 25 becomes the default of now. Returns the channels, "a, b".
std::string moveOldOverhead(picojson::value& document);
// Returns what moveOldOverhead changed.
std::string readConfigFile(std::string const& path, std::map<std::string, std::string>* globals, std::string* channelsJson);
void logMovedOverhead(std::string const& channels);

std::string channelToJson(ChannelConfig const& channel, bool includeSecrets);
ChannelConfig channelFromJson(std::string const& json, ChannelConfig const* previous);
std::string configToJson(LoadedConfig const& loaded, bool includeSecrets);
std::string configToEnv(Config const& config);
// GET /api/v1/info: versions, the node label, the announced address and the config file.
std::string infoJson(Config const& config);

std::map<std::string, std::string> globalValues(Config const& config);
// A changed value of `before` that applies only after a restart.
bool needsRestart(Config const& before, Config const& after);
// The settings that belong in the file: not the ones the environment has, and not the ones that
// follow another setting (the Query API, the output directory).
std::map<std::string, std::string> savedValues(LoadedConfig const& loaded);
// NMOS_HOST_ADDRESS and MXL_HISTORY_DURATION_MS have more names: the one the origin is kept under.
std::string mainName(std::string const& key);
// The keys in a document that this version does not know, as "srt.latencyms". Entries of lists are
// not looked at.
std::vector<std::string> unknownConfigKeys(std::string const& text);
std::vector<std::string> unknownChannelKeys(std::string const& text);
std::vector<std::string> globalKeys();
void validateConfig(Config const& config);
// The labels more than one channel has, with those channels' ids.
std::map<std::string, std::vector<std::string>> duplicateLabels(Config const& config);
// The channels with a passphrase that SRT does not take (it needs 10 to 80 bytes).
std::set<std::string> badPassphrases(Config const& config);
// Why the channel must not start: its main link or enabled backup has internet exposure and such a
// passphrase. Empty when it may.
std::string startRefusal(ChannelConfig const& channel);
// Throws with the names of the channels in `next` that have such a passphrase and did not have the
// same one in `current`: a value of an older configuration stays, a new one is refused. Also when
// the change would make an old one stop its channel.
void refuseNewBadPassphrases(Config const& next, Config const& current);
// An egress's transport stream in bit/s: the encoders' rates and 8 % for the muxer. With mux cbr the
// stream has about this rate, with vbr at most.
std::int64_t egressRate(EgressSettings const& egress);
// What an egress of that rate may send again, in bytes/s. An `overhead` of 0 or less is the default.
std::int64_t resendLimit(std::int64_t sendBps, int overhead);
std::string assignListenerPort(Config const& config, ChannelConfig const& channel);

AccessPolicy policyFor(SrtEndpointConfig const& endpoint);
} // namespace srtgw
