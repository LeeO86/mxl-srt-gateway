#pragma once

#include "config/store.hpp"
#include "media/engine.hpp"
#include "nmos/ids.hpp"
#include "ops/metrics.hpp"
#include "util/jsonutil.hpp"

#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace srtgw
{
class ChannelManager
{
public:
    explicit ChannelManager(ConfigStore& store);
    ~ChannelManager();

    void start();
    void stop();
    // True once the channels run and every ingest has its output flows; stays true until stop().
    [[nodiscard]] bool ready() const;
    [[nodiscard]] std::string statusJson() const;
    [[nodiscard]] std::string channelJson(std::string const& id, bool found) const;
    [[nodiscard]] std::vector<std::uint8_t> thumbnail(std::string const& id) const;
    [[nodiscard]] ProcessMetrics metrics() const;
    void setRoute(std::string const& id, bool video, FlowRoute route);
    [[nodiscard]] FlowRoute route(std::string const& id, bool video) const;
    // The NMOS senders of an ingest channel: output 0 is the video, 1 the first audio output.
    // Switched off, its flow is not written; the SRT input stays. Kept in senders.json.
    // `client` is who asked for it, for the log.
    void setSender(std::string const& id, std::size_t output, bool on, std::string const& client);
    // Not switched off; its flow is written while the channel runs.
    [[nodiscard]] bool senderWanted(std::string const& id, std::size_t output) const;
    // What NMOS has set: the routes of the receivers and the senders switched off, for the export.
    [[nodiscard]] picojson::value connections() const;
    // Why the "connections" of an exported document cannot be used; empty when they can.
    [[nodiscard]] static std::string checkConnections(picojson::value const& document);
    // Sets them: a receiver that is not in the document is disconnected, a sender not in it is on.
    void setConnections(picojson::value const& document);
    // The media thread that has not moved for 10 s, e.g. "tx1 egress"; empty when all do.
    [[nodiscard]] std::string stalledThread() const;
    [[nodiscard]] std::shared_ptr<MxlDomain> outputDomain() const;
    [[nodiscard]] NmosIds ids() const;

private:
    void supervise();
    std::shared_ptr<MxlDomain> openInput(std::string const& domainId, std::string const& flowId, std::string const& current, bool* mirror);
    void launch(ChannelConfig const& channel);
    void loadRoutes();
    void saveRoutes() const;
    void loadSenders();
    void saveSenders() const;
    // Replaces a file in the state directory by what `content` returns under mu_.
    void saveState(std::string const& name, std::string (ChannelManager::*content)() const) const;
    // The content of routes.json and of senders.json; need mu_.
    [[nodiscard]] std::string routesJson() const;
    [[nodiscard]] std::string sendersJson() const;
    // The sender is switched off; needs mu_.
    [[nodiscard]] bool isOff(std::string const& id, std::size_t output) const;

    ConfigStore& store_;
    std::shared_ptr<MxlDomain> output_;
    NmosIds ids_;
    std::atomic<bool> stop_{true};
    std::atomic<bool> ready_{false};
    mutable std::atomic<bool> flowsSeen_{false};
    std::thread supervisor_;
    mutable std::mutex mu_;
    // Held while a state file is written, so the newest one is written last. Not mu_: every egress
    // asks for its route on every grain, and a flush can take long.
    mutable std::mutex stateFileMu_;
    struct Slot
    {
        std::string signature;
        std::unique_ptr<IngestPipeline> ingest;
        std::unique_ptr<EgressPipeline> egress;
    };
    std::map<std::string, Slot> slots_;
    // Asks a slot's pipeline to stop, without waiting.
    static void stopSlot(Slot& slot);
    std::map<std::string, FlowRoute> videoRoutes_;
    std::map<std::string, FlowRoute> audioRoutes_;
    std::uint64_t routeGeneration_ = 0;
    // The senders switched off, by channel: "video", "audio 1", ...
    std::map<std::string, std::set<std::string>> sendersOff_;
};
} // namespace srtgw
