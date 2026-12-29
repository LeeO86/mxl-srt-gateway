#include "channel/runtime.hpp"

#include "nmos/ids.hpp"
#include "srt/url.hpp"
#include "util/file.hpp"
#include "util/jsonutil.hpp"
#include "util/logging.hpp"
#include "util/net.hpp"
#include "util/uuid.hpp"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>

namespace srtgw
{
namespace
{
std::string jsonEscape(std::string const& text)
{
    return log::jsonEscape(text);
}

double readRss()
{
    std::ifstream in("/proc/self/statm");
    double pages = 0;
    in >> pages >> pages;
    return pages * 4096.0;
}

double readCpuSeconds()
{
    timespec ts{};
    ::clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) / 1e9;
}

std::string senderName(std::size_t output)
{
    return output == 0 ? "video" : "audio " + std::to_string(output);
}

FlowRoute readRoute(picojson::value const& value)
{
    FlowRoute route;
    route.active = json::fieldBool(value, "active", false);
    route.domainId = json::fieldString(value, "domain_id", "");
    route.flowId = json::fieldString(value, "flow_id", "");
    route.senderId = json::fieldString(value, "sender_id", "");
    return route;
}

bool sameRoute(FlowRoute const& a, FlowRoute const& b)
{
    return a.active == b.active && a.domainId == b.domainId && a.flowId == b.flowId && a.senderId == b.senderId;
}
} // namespace

ChannelManager::ChannelManager(ConfigStore& store)
    : store_(store)
    , ids_(makeNmosIds(store.config().nmosSeed))
{
}

ChannelManager::~ChannelManager()
{
    stop();
}

NmosIds ChannelManager::ids() const
{
    return ids_;
}

std::shared_ptr<MxlDomain> ChannelManager::outputDomain() const
{
    return output_;
}

void ChannelManager::loadRoutes()
{
    auto const path = store_.config().stateDir + "/routes.json";
    std::ifstream in(path);
    if (!in)
    {
        return;
    }
    std::stringstream buffer;
    buffer << in.rdbuf();
    std::string error;
    auto const root = json::parse(buffer.str(), &error);
    if (!error.empty() || !root.is<picojson::object>())
    {
        log::warn("routes_unreadable", {{"path", path}});
        return;
    }
    for (auto const& item : root.get<picojson::object>())
    {
        if (json::has(item.second, "video"))
        {
            videoRoutes_[item.first] = readRoute(*json::field(item.second, "video"));
        }
        if (json::has(item.second, "audio"))
        {
            audioRoutes_[item.first] = readRoute(*json::field(item.second, "audio"));
        }
    }
    log::info("routes_loaded", {{"path", path}});
}

std::string ChannelManager::routesJson() const
{
    picojson::object root;
    std::map<std::string, int> ids;
    for (auto const& item : videoRoutes_)
    {
        ids[item.first] = 1;
    }
    for (auto const& item : audioRoutes_)
    {
        ids[item.first] = 1;
    }
    auto write = [](FlowRoute const& route) {
        picojson::object obj;
        obj["active"] = picojson::value(route.active);
        obj["domain_id"] = picojson::value(route.domainId);
        obj["flow_id"] = picojson::value(route.flowId);
        obj["sender_id"] = picojson::value(route.senderId);
        return picojson::value(obj);
    };
    for (auto const& item : ids)
    {
        picojson::object channel;
        if (videoRoutes_.count(item.first) != 0)
        {
            channel["video"] = write(videoRoutes_.at(item.first));
        }
        if (audioRoutes_.count(item.first) != 0)
        {
            channel["audio"] = write(audioRoutes_.at(item.first));
        }
        root[item.first] = picojson::value(channel);
    }
    return picojson::value(root).serialize();
}

void ChannelManager::saveRoutes() const
{
    saveState("routes", &ChannelManager::routesJson);
}

void ChannelManager::loadSenders()
{
    auto const path = store_.config().stateDir + "/senders.json";
    std::ifstream in(path);
    if (!in)
    {
        return;
    }
    std::stringstream buffer;
    buffer << in.rdbuf();
    std::string error;
    auto const root = json::parse(buffer.str(), &error);
    auto const off = json::field(root, "off");
    if (!error.empty() || !off || !off->is<picojson::object>())
    {
        log::warn("senders_unreadable", {{"path", path}});
        return;
    }
    for (auto const& item : off->get<picojson::object>())
    {
        for (auto const& name : json::fieldStringList(*off, item.first))
        {
            sendersOff_[item.first].insert(name);
        }
    }
}

std::string ChannelManager::sendersJson() const
{
    picojson::object off;
    for (auto const& item : sendersOff_)
    {
        picojson::array names;
        for (auto const& name : item.second)
        {
            names.emplace_back(name);
        }
        off[item.first] = picojson::value(names);
    }
    picojson::object root;
    root["off"] = picojson::value(off);
    return picojson::value(root).serialize();
}

void ChannelManager::saveSenders() const
{
    saveState("senders", &ChannelManager::sendersJson);
}

void ChannelManager::saveState(std::string const& name, std::string (ChannelManager::*content)() const) const
{
    auto const dir = store_.config().stateDir;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec)
    {
        log::warn(name + "_not_saved", {{"path", dir}, {"error", ec.message()}});
        return;
    }
    auto const path = dir + "/" + name + ".json";
    std::lock_guard const fileLock{stateFileMu_};
    std::string text;
    {
        std::lock_guard const lock{mu_};
        text = (this->*content)();
    }
    std::string error;
    if (!replaceFile(path, text + "\n", &error))
    {
        log::warn(name + "_not_saved", {{"path", path}, {"error", error}});
    }
}

void ChannelManager::start()
{
    auto const config = store_.config();
    ids_ = makeNmosIds(config.nmosSeed);
    for (auto const& channel : config.channels)
    {
        if (!channel.enabled || !startRefusal(channel).empty() || channel.srt.mode == "caller" || channel.srt.localPort == 0)
        {
            continue;
        }
        std::string bindError;
        if (!udpBindAvailable(channel.srt.localAddress, channel.srt.localPort, &bindError))
        {
            throw std::runtime_error("cannot bind UDP " + channel.id + " port " + std::to_string(channel.srt.localPort) + ": " + bindError);
        }
    }
    output_ = std::make_shared<MxlDomain>(config.mxlOutputDomainDir, config.mxlOutputDomainId, config.historyDurationNs, true);
    stop_.store(false);
    ready_.store(true);
    loadRoutes();
    loadSenders();
    for (auto const& channel : config.channels)
    {
        if (channel.enabled && startRefusal(channel).empty())
        {
            launch(channel);
        }
    }
    supervisor_ = std::thread([this] { supervise(); });
    log::info("channels_started", {{"count", std::to_string(config.channels.size())}});
}

void ChannelManager::stop()
{
    stop_.store(true);
    if (supervisor_.joinable())
    {
        supervisor_.join();
    }
    // The pipelines are stopped outside mu_: an egress asks route() (which takes mu_) on every
    // grain, so joining it under mu_ deadlocked the shutdown with two egress channels or more
    // (the second one blocked in route() while the first was being stopped). All are asked to
    // stop first, so they end in parallel.
    std::map<std::string, Slot> stopping;
    {
        std::lock_guard const lock{mu_};
        stopping.swap(slots_);
        ready_.store(false);
    }
    for (auto& item : stopping)
    {
        stopSlot(item.second);
    }
    stopping.clear();
}

void ChannelManager::stopSlot(Slot& slot)
{
    if (slot.ingest)
    {
        slot.ingest->requestStop();
    }
    if (slot.egress)
    {
        slot.egress->requestStop();
    }
}

bool ChannelManager::ready() const
{
    if (ready_.load() && !flowsSeen_.load())
    {
        std::lock_guard const lock{mu_};
        for (auto const& slot : slots_)
        {
            if (slot.second.ingest && !slot.second.ingest->flowsOpen())
            {
                return false;
            }
        }
        flowsSeen_.store(true);
    }
    return ready_.load();
}

void ChannelManager::launch(ChannelConfig const& channel)
{
    Slot slot;
    slot.signature = channelToJson(channel, true);
    auto const config = store_.config();
    if (channel.direction == "ingest")
    {
        std::vector<std::string> audioIds;
        for (std::size_t i = 0; i < channel.audioOutputs.size(); ++i)
        {
            audioIds.push_back(ids_.audioFlow(channel, static_cast<int>(i)));
        }
        auto decoder = channel.decoder.empty() ? config.decoder : channel.decoder;
        auto configured = channel;
        configured.announceAddress = config.hostAddress;
        slot.ingest = std::make_unique<IngestPipeline>(configured, output_, ids_.videoFlow(channel), audioIds, decoder);
        }
    else
    {
        auto encoder = channel.encoder.empty() ? config.encoder : channel.encoder;
        auto configured = channel;
        configured.announceAddress = config.hostAddress;
        slot.egress = std::make_unique<EgressPipeline>(configured, encoder, [this](std::string const& id, std::string const& flow, std::string const& current, bool* mirror) { return openInput(id, flow, current, mirror); },
            [this, id = channel.id](bool video) { return route(id, video); });
    }
    IngestPipeline* ingest = nullptr;
    EgressPipeline* egress = nullptr;
    {
        std::lock_guard const lock{mu_};
        auto const id = channel.id;
        slots_[id] = std::move(slot);
        ingest = slots_[id].ingest.get();
        egress = slots_[id].egress.get();
        for (std::size_t output = 0; ingest != nullptr && output <= channel.audioOutputs.size(); ++output)
        {
            ingest->setOutput(output, !isOff(id, output));
        }
    }
    if (ingest != nullptr)
    {
        ingest->start();
    }
    if (egress != nullptr)
    {
        egress->start();
    }
}

std::shared_ptr<MxlDomain> ChannelManager::openInput(std::string const& domainId, std::string const& flowId, std::string const& current, bool* mirror)
{
    auto const config = store_.config();
    *mirror = false;
    if (domainId.empty())
    {
        return nullptr;
    }
    // A mirror has the id of its origin, so there can be more than one directory with it. The files
    // of a dead writer stay, so the flow's directory does not say that the flow is alive.
    std::vector<DomainRecord> withFlow;
    std::vector<DomainRecord> without;
    for (auto const& domain : scanDomains(config.mxlDomainScanPath))
    {
        FlowFileId file;
        if (sameUuid(domain.id, domainId))
        {
            (flowFileId(domain.path, flowId, &file) ? withFlow : without).push_back(domain);
        }
    }
    // A new MXL instance for each caller: MXL shares one reader per flow id within an instance,
    // so a reader still open elsewhere in a shared instance would hand back the deleted files of
    // a re-created flow.
    auto const open = [&](DomainRecord const& domain) -> std::shared_ptr<MxlDomain> {
        try
        {
            *mirror = domain.mirror;
            return std::make_shared<MxlDomain>(domain.path, domainId, config.historyDurationNs, false);
        }
        catch (std::exception const& ex)
        {
            log::warn("mxl_input_domain_failed", {{"id", domainId}, {"error", ex.what()}});
            return nullptr;
        }
    };
    if (withFlow.size() > 1 || !current.empty())
    {
        for (auto const& domain : withFlow)
        {
            auto const candidate = domain.path == current ? nullptr : open(domain);
            if (candidate && candidate->flowLive(flowId))
            {
                return candidate;
            }
        }
    }
    if (!current.empty())
    {
        return nullptr;
    }
    // Written nowhere now: a directory with the flow before one without, the origin before a mirror.
    for (auto const* list : {&withFlow, &without})
    {
        for (bool const wanted : {false, true})
        {
            for (auto const& domain : *list)
            {
                if (domain.mirror == wanted)
                {
                    return open(domain);
                }
            }
        }
    }
    return sameUuid(domainId, config.mxlOutputDomainId) ? open({config.mxlOutputDomainDir, domainId, false}) : nullptr;
}

void ChannelManager::supervise()
{
    std::set<std::pair<std::string, std::string>> senders;
    std::map<std::string, std::vector<std::string>> sameLabel;
    std::set<std::string> badPassphrase;
    std::set<std::string> refused;
    std::string stalled;
    while (!stop_.load())
    {
        auto const config = store_.config();
        // Another gateway with the same settings that stopped may have removed the domain while no flow
        // was written in it: back before the next flow is made.
        std::error_code ec;
        if (output_ && !std::filesystem::exists(output_->path() + "/domain_def.json", ec) && !ec)
        {
            std::string error;
            bool const restored = ensureOutputDomain(output_->path(), output_->id(), config.historyDurationNs, &error);
            log::warn("output_domain_lost", {{"path", output_->path()}, {"restored", restored ? "true" : "false"}, {"error", error}});
        }
        // A deleted channel or audio output takes its switched-off senders along: a new one starts on.
        auto const before = std::exchange(senders, {});
        for (auto const& channel : config.channels)
        {
            for (std::size_t output = 0; channel.direction == "ingest" && output <= channel.audioOutputs.size(); ++output)
            {
                senders.insert({channel.id, senderName(output)});
            }
        }
        bool forgotten = false;
        for (auto const& sender : before)
        {
            std::lock_guard const lock{mu_};
            auto const off = sendersOff_.find(sender.first);
            if (senders.count(sender) == 0 && off != sendersOff_.end() && off->second.erase(sender.second) != 0)
            {
                forgotten = true;
                if (off->second.empty())
                {
                    sendersOff_.erase(off);
                }
            }
        }
        if (forgotten)
        {
            saveSenders();
        }
        auto const labels = duplicateLabels(config);
        for (auto const& item : labels)
        {
            if (sameLabel.count(item.first) == 0 || sameLabel.at(item.first) != item.second)
            {
                std::string ids;
                for (auto const& id : item.second)
                {
                    ids += (ids.empty() ? "" : ", ") + id;
                }
                log::warn("channel_label_duplicate", {{"label", item.first}, {"channels", ids}, {"detail", "their senders or receivers cannot be told apart by label"}});
            }
        }
        sameLabel = labels;
        auto badLengths = badPassphrases(config);
        std::set<std::string> nowRefused;
        for (auto const& channel : config.channels)
        {
            auto const reason = channel.enabled ? startRefusal(channel) : std::string{};
            if (reason.empty())
            {
                continue;
            }
            badLengths.erase(channel.id);
            nowRefused.insert(channel.id);
            if (refused.count(channel.id) == 0)
            {
                log::error("channel_not_started", {{"channel", channel.id}, {"error", reason}});
            }
        }
        refused = nowRefused;
        for (auto const& id : badLengths)
        {
            if (badPassphrase.count(id) == 0)
            {
                log::warn("srt_passphrase_length", {{"channel", id}, {"detail", "SRT takes 10 to 80 bytes and ignores this passphrase: the link is not encrypted"}});
            }
        }
        badPassphrase = badLengths;
        auto const nowStalled = stalledThread();
        if (nowStalled != stalled)
        {
            nowStalled.empty() ? log::warn("media_thread_moves_again", {{"thread", stalled}}) : log::error("media_thread_stalled", {{"thread", nowStalled}});
            stalled = nowStalled;
        }
        std::map<std::string, ChannelConfig> wanted;
        for (auto const& channel : config.channels)
        {
            if (channel.enabled && startRefusal(channel).empty())
            {
                wanted[channel.id] = channel;
            }
        }
        std::vector<ChannelConfig> starting;
        // Channels that go are stopped outside mu_ (see stop()).
        std::vector<Slot> removed;
        {
            std::lock_guard const lock{mu_};
            for (auto it = slots_.begin(); it != slots_.end();)
            {
                auto const found = wanted.find(it->first);
                if (found == wanted.end() || channelToJson(found->second, true) != it->second.signature)
                {
                    removed.push_back(std::move(it->second));
                    it = slots_.erase(it);
                }
                else
                {
                    wanted.erase(found);
                    ++it;
                }
            }
            for (auto const& item : wanted)
            {
                if (slots_.count(item.first) == 0)
                {
                    starting.push_back(item.second);
                }
            }
        }
        for (auto& slot : removed)
        {
            stopSlot(slot);
        }
        removed.clear();
        for (auto const& channel : starting)
        {
            try
            {
                launch(channel);
            }
            catch (std::exception const& ex)
            {
                log::error("channel_start_failed", {{"channel", channel.id}, {"error", ex.what()}});
            }
        }
        if (output_)
        {
            output_->garbageCollect();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
    }
}

void ChannelManager::setRoute(std::string const& id, bool video, FlowRoute route)
{
    {
        std::lock_guard const lock{mu_};
        route.generation = ++routeGeneration_;
        log::info("route_updated", {{"channel", id}, {"kind", video ? "video" : "audio"}, {"flow", route.flowId}});
        (video ? videoRoutes_ : audioRoutes_)[id] = std::move(route);
    }
    saveRoutes();
}

FlowRoute ChannelManager::route(std::string const& id, bool video) const
{
    std::lock_guard const lock{mu_};
    auto const& table = video ? videoRoutes_ : audioRoutes_;
    auto const it = table.find(id);
    if (it == table.end())
    {
        return {};
    }
    return it->second;
}

bool ChannelManager::isOff(std::string const& id, std::size_t output) const
{
    auto const it = sendersOff_.find(id);
    return it != sendersOff_.end() && it->second.count(senderName(output)) != 0;
}

void ChannelManager::setSender(std::string const& id, std::size_t output, bool on, std::string const& client)
{
    {
        std::lock_guard const lock{mu_};
        if (isOff(id, output) == !on)
        {
            return;
        }
        if (on)
        {
            sendersOff_[id].erase(senderName(output));
            if (sendersOff_[id].empty())
            {
                sendersOff_.erase(id);
            }
        }
        else
        {
            sendersOff_[id].insert(senderName(output));
        }
        auto const slot = slots_.find(id);
        if (slot != slots_.end() && slot->second.ingest)
        {
            slot->second.ingest->setOutput(output, on);
        }
    }
    log::info(on ? "sender_enabled" : "sender_disabled", {{"channel", id}, {"sender", senderName(output)}, {"client", client}});
    saveSenders();
}

bool ChannelManager::senderWanted(std::string const& id, std::size_t output) const
{
    std::lock_guard const lock{mu_};
    return !isOff(id, output);
}

picojson::value ChannelManager::connections() const
{
    auto const config = store_.config();
    std::lock_guard const lock{mu_};
    std::string error;
    auto routes = json::parse(routesJson(), &error);
    auto off = *json::field(json::parse(sendersJson(), &error), "off");
    // What a deleted channel had is not a connection any more.
    for (auto* items : {&routes.get<picojson::object>(), &off.get<picojson::object>()})
    {
        std::erase_if(*items, [&](auto const& item) {
            return std::none_of(config.channels.begin(), config.channels.end(), [&](ChannelConfig const& channel) { return channel.id == item.first; });
        });
    }
    picojson::object out;
    out["receivers"] = routes;
    out["senders_off"] = off;
    return picojson::value(out);
}

std::string ChannelManager::checkConnections(picojson::value const& document)
{
    auto const connections = json::field(document, "connections");
    auto const receivers = connections ? json::field(*connections, "receivers") : std::nullopt;
    auto const off = connections ? json::field(*connections, "senders_off") : std::nullopt;
    if (!receivers || !receivers->is<picojson::object>() || !off || !off->is<picojson::object>())
    {
        return "the document has no connections (receivers and senders_off)";
    }
    for (auto const& channel : receivers->get<picojson::object>())
    {
        for (char const* essence : {"video", "audio"})
        {
            auto const route = json::field(channel.second, essence);
            bool valid = channel.second.is<picojson::object>() && (!route || (route->is<picojson::object>() && json::has(*route, "active")));
            for (char const* key : {"active", "domain_id", "flow_id", "sender_id"})
            {
                auto const value = route ? json::field(*route, key) : std::nullopt;
                valid = valid && (!value || (std::string(key) == "active" ? value->is<bool>() : value->is<std::string>()));
            }
            if (!valid)
            {
                return "connections of " + channel.first + ": " + essence + " needs active (true or false); domain_id, flow_id and sender_id are strings";
            }
        }
    }
    for (auto const& channel : off->get<picojson::object>())
    {
        bool valid = channel.second.is<picojson::array>();
        for (auto const& name : json::fieldStringList(*off, channel.first))
        {
            valid = valid && (name == "video" || name.rfind("audio ", 0) == 0);
        }
        if (!valid)
        {
            return "senders_off of " + channel.first + " is a list of \"video\", \"audio 1\", ...";
        }
    }
    return {};
}

void ChannelManager::setConnections(picojson::value const& document)
{
    auto const connections = *json::field(document, "connections");
    auto const receivers = *json::field(connections, "receivers");
    auto const off = *json::field(connections, "senders_off");
    for (auto const& channel : store_.config().channels)
    {
        if (channel.direction == "egress")
        {
            auto const routes = json::field(receivers, channel.id);
            for (bool const video : {true, false})
            {
                auto const current = route(channel.id, video);
                auto const saved = routes ? json::field(*routes, video ? "video" : "audio") : std::nullopt;
                auto wanted = saved ? readRoute(*saved) : current;
                wanted.active = saved && wanted.active;
                // The same connection goes on without an interruption.
                if (!sameRoute(wanted, current))
                {
                    setRoute(channel.id, video, wanted);
                }
            }
            continue;
        }
        auto const names = json::fieldStringList(off, channel.id);
        for (std::size_t output = 0; output <= channel.audioOutputs.size(); ++output)
        {
            setSender(channel.id, output, std::find(names.begin(), names.end(), senderName(output)) == names.end(), "configuration import");
        }
    }
}

std::string ChannelManager::stalledThread() const
{
    std::lock_guard const lock{mu_};
    for (auto const& slot : slots_)
    {
        if (slot.second.ingest && slot.second.ingest->stalled())
        {
            return slot.first + " ingest";
        }
        if (slot.second.egress && slot.second.egress->stalled())
        {
            return slot.first + " egress";
        }
    }
    return {};
}

std::string ChannelManager::statusJson() const
{
    std::ostringstream out;
    out << "{\"ready\":" << (ready_.load() ? "true" : "false") << ",\"channels\":[";
    auto const config = store_.config();
    bool first = true;
    for (auto const& channel : config.channels)
    {
        if (!first)
        {
            out << ',';
        }
        first = false;
        out << channelJson(channel.id, true);
    }
    out << "]}";
    return out.str();
}

std::string ChannelManager::channelJson(std::string const& id, bool wrapped) const
{
    PipelineStatus status;
    bool found = false;
    {
        std::lock_guard const lock{mu_};
        auto const it = slots_.find(id);
        if (it != slots_.end())
        {
            found = true;
            status = it->second.ingest ? it->second.ingest->status() : it->second.egress->status();
        }
    }
    ChannelConfig channel;
    bool haveChannel = false;
    auto const config = store_.config();
    for (auto const& item : config.channels)
    {
        if (item.id == id)
        {
            channel = item;
            haveChannel = true;
        }
    }
    if (!haveChannel)
    {
        return wrapped ? "{}" : "";
    }
    if (!found)
    {
        status.error = channel.enabled ? startRefusal(channel) : "";
        status.state = !status.error.empty() ? "error" : channel.enabled ? "connecting" : "idle";
        status.targetFormat = channel.target.label();
    }
    auto const videoRoute = route(id, true);
    auto const audioRoute = route(id, false);
    std::ostringstream out;
    out << "{\"id\":\"" << jsonEscape(id) << "\",\"label\":\"" << jsonEscape(channel.label) << "\",\"direction\":\"" << channel.direction
        << "\",\"label_duplicate\":" << (duplicateLabels(config).count(channel.label) != 0 ? "true" : "false")
        << ",\"passphrase_length_wrong\":" << (badPassphrases(config).count(id) != 0 ? "true" : "false")
        << ",\"enabled\":" << (channel.enabled ? "true" : "false") << ",\"state\":\"" << status.state << "\",\"error\":\"" << jsonEscape(status.error)
        << "\",\"peer\":\"" << jsonEscape(status.peer) << "\",\"source_format\":\"" << jsonEscape(status.sourceFormat) << "\",\"target_format\":\""
        << jsonEscape(status.targetFormat.empty() ? channel.target.label() : status.targetFormat) << "\",\"decoder\":\"" << jsonEscape(status.decoder)
        << "\",\"encoder\":\"" << jsonEscape(status.encoder) << "\",\"video_codec_hw\":\"" << videoCodecHw(status.decoder, status.encoder) << "\",\"frames\":" << status.frames << ",\"repeats\":" << status.repeats << ",\"drops\":" << status.drops
        << ",\"repeated_frames\":" << status.repeatedFrames << ",\"slate_frames\":" << status.slateFrames << ",\"audio_silent_grains\":" << status.audioSilentGrains
        << ",\"audio_drift_ppm\":" << status.driftPpm << ",\"audio_fifo_ms\":" << status.fifoMs
        << ",\"audio_hold_ms\":" << status.audioHoldMs << ",\"audio_underrun_samples\":" << status.audioUnderrunSamples << ",\"av_resyncs\":{\"video\":" << status.avResyncsVideo
        << ",\"audio\":" << status.avResyncsAudio << "}" << ",\"decode_fps\":" << status.decodeFps << ",\"codec_delay_ms\":" << status.codecDelayMs
        << ",\"encode_fps\":" << status.encodeFps << ",\"failover_active\":" << (status.failover ? "true" : "false") << ",\"timecode\":\""
        << jsonEscape(status.timecode) << "\",\"request\":\"" << jsonEscape(status.request) << "\",\"peer_url\":\""
        << jsonEscape(peerUrl(channel.srt, config.hostAddress, false, config.peerUrlHost)) << "\",\"connect_failures\":" << status.connectFailure.total
        << ",\"last_failure\":\"" << jsonEscape(status.connectFailure.reason) << "\",\"last_failure_at\":\"" << jsonEscape(status.connectFailure.at)
        << "\",\"srt\":{\"rtt_ms\":" << status.srt.rttMs
        << ",\"loss\":" << status.srt.pktLoss << ",\"retrans\":" << status.srt.pktRetrans << ",\"drop\":" << status.srt.pktDrop
        << ",\"bitrate_bps\":" << status.srt.bitrateBps << ",\"buffer_ms\":" << status.srt.bufferMs << ",\"connected\":"
        << (status.srt.connected ? "true" : "false") << ",\"streamid\":\"" << jsonEscape(status.srt.streamId) << "\"},\"meters\":[";
    for (std::size_t i = 0; i < status.meters.size(); ++i)
    {
        if (i != 0)
        {
            out << ',';
        }
        out << status.meters[i];
    }
    out << "],\"tracks\":[";
    for (std::size_t i = 0; i < status.tracks.size(); ++i)
    {
        if (i != 0)
        {
            out << ',';
        }
        auto const& track = status.tracks[i];
        out << "{\"pid\":" << track.pid << ",\"codec\":\"" << jsonEscape(track.codec) << "\",\"layout\":\"" << jsonEscape(track.layout)
            << "\",\"language\":\"" << jsonEscape(track.language) << "\",\"missing\":" << (track.missing ? "true" : "false") << "}";
    }
    out << "],\"alarms\":[";
    for (std::size_t i = 0; i < status.alarms.size(); ++i)
    {
        if (i != 0)
        {
            out << ',';
        }
        out << "\"" << jsonEscape(status.alarms[i]) << "\"";
    }
    out << "],\"flows\":{\"video\":\"" << (channel.direction == "ingest" ? ids_.videoFlow(channel) : videoRoute.flowId) << "\",\"audio\":[";
    if (channel.direction == "ingest")
    {
        for (std::size_t i = 0; i < channel.audioOutputs.size(); ++i)
        {
            if (i != 0)
            {
                out << ',';
            }
            out << "\"" << ids_.audioFlow(channel, static_cast<int>(i)) << "\"";
        }
    }
    else if (!audioRoute.flowId.empty())
    {
        out << "\"" << audioRoute.flowId << "\"";
    }
    out << "]},\"senders\":[";
    for (std::size_t output = 0; channel.direction == "ingest" && output <= channel.audioOutputs.size(); ++output)
    {
        out << (output == 0 ? "" : ",") << "{\"name\":\"" << senderName(output) << "\",\"id\":\""
            << (output == 0 ? ids_.videoSender(channel) : ids_.audioSender(channel, static_cast<int>(output) - 1)) << "\",\"enabled\":"
            << (channel.enabled && senderWanted(channel.id, output) ? "true" : "false") << "}";
    }
    out << "],\"route\":{\"video_domain\":\"" << videoRoute.domainId << "\",\"video_flow\":\"" << videoRoute.flowId << "\",\"video_active\":"
        << (videoRoute.active ? "true" : "false") << ",\"audio_domain\":\"" << audioRoute.domainId << "\",\"audio_flow\":\"" << audioRoute.flowId
        << "\",\"audio_active\":" << (audioRoute.active ? "true" : "false") << "},\"thumbnail\":\"/api/v1/channels/" << jsonEscape(id) << "/thumbnail\"}";
    return out.str();
}

std::vector<std::uint8_t> ChannelManager::thumbnail(std::string const& id) const
{
    std::lock_guard const lock{mu_};
    auto const it = slots_.find(id);
    if (it == slots_.end())
    {
        return {};
    }
    auto const status = it->second.ingest ? it->second.ingest->status() : it->second.egress->status();
    return status.jpeg;
}

ProcessMetrics ChannelManager::metrics() const
{
    ProcessMetrics metrics;
    metrics.residentBytes = readRss();
    metrics.cpuSeconds = readCpuSeconds();
    for (auto const& channel : store_.config().channels)
    {
        for (std::size_t output = 0; channel.direction == "ingest" && output <= channel.audioOutputs.size(); ++output)
        {
            metrics.senders.push_back({channel.id, senderName(output), channel.enabled && senderWanted(channel.id, output)});
        }
        if (channel.enabled && !startRefusal(channel).empty())
        {
            ChannelMetrics item;
            item.id = channel.id;
            item.egress = channel.direction == "egress";
            item.state = stateCode("error");
            metrics.channels.push_back(std::move(item));
        }
    }
    std::lock_guard const lock{mu_};
    for (auto const& slot : slots_)
    {
        auto const status = slot.second.ingest ? slot.second.ingest->status() : slot.second.egress->status();
        ChannelMetrics item;
        item.id = slot.first;
        item.egress = slot.second.egress != nullptr;
        item.state = stateCode(status.state);
        item.srtRttMs = status.srt.rttMs;
        item.pktLoss = status.srt.pktLoss;
        item.pktRetrans = status.srt.pktRetrans;
        item.pktDrop = status.srt.pktDrop;
        item.bitrateBps = status.srt.bitrateBps;
        item.bufferMs = status.srt.bufferMs;
        item.connected = status.srt.connected ? 1 : 0;
        item.connectFailures = status.connectFailure.total;
        item.videoFrames = status.frames;
        item.repeats = status.repeats;
        item.drops = status.drops;
        item.flowReopensRecreated = status.flowReopensRecreated;
        item.flowReopensStalled = status.flowReopensStalled;
        item.repeatedFrames = status.repeatedFrames;
        item.slateFrames = status.slateFrames;
        item.audioSilentGrains = status.audioSilentGrains;
        item.audioMissingSamples = status.audioMissingSamples;
        item.avResyncsVideo = status.avResyncsVideo;
        item.avResyncsAudio = status.avResyncsAudio;
        item.avResyncJumpVideoMs = status.avResyncJumpVideoMs;
        item.avResyncJumpAudioMs = status.avResyncJumpAudioMs;
        item.audioDriftPpm = status.driftPpm;
        item.audioFifoMs = status.fifoMs;
        item.audioUnderrunSamples = status.audioUnderrunSamples;
        item.audioHoldMs = status.audioHoldMs;
        item.decodeErrors = status.decodeErrors;
        item.decodeFps = status.decodeFps;
        item.codecDelayMs = status.codecDelayMs;
        item.encodeFps = status.encodeFps;
        item.encodeLatencyCount = status.encodeLatencyCount;
        item.encodeLatencySum = status.encodeLatencySum;
        item.encodeLatencyBuckets = status.latencyBuckets;
        item.failoverActive = status.failover ? 1 : 0;
        item.decoder = status.decoder;
        item.encoder = status.encoder;
        item.sourceFormat = status.sourceFormat;
        item.targetFormat = status.targetFormat;
        metrics.channels.push_back(std::move(item));
    }
    return metrics;
}
} // namespace srtgw
