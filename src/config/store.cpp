#include "config/store.hpp"

#include "util/file.hpp"
#include "util/jsonutil.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace srtgw
{
namespace
{
// Puts `passphrase` into parent[key], an SRT endpoint, unless the endpoint has one.
void keepPassphrase(picojson::value& parent, std::string const& key, std::string const& passphrase)
{
    if (!parent.is<picojson::object>() || !json::has(parent, key))
    {
        return;
    }
    auto& endpoint = parent.get<picojson::object>()[key];
    if (endpoint.is<picojson::object>() && !json::has(endpoint, "passphrase"))
    {
        endpoint.get<picojson::object>()["passphrase"] = picojson::value(passphrase);
    }
}
} // namespace

ConfigStore::ConfigStore(LoadedConfig loaded)
    : loaded_(std::move(loaded))
{
}

LoadedConfig ConfigStore::snapshot() const
{
    std::lock_guard const lock{mutex_};
    return loaded_;
}

Config ConfigStore::config() const
{
    std::lock_guard const lock{mutex_};
    return loaded_.config;
}

void ConfigStore::setRestartRequired(bool value)
{
    std::lock_guard const change{changeMutex_};
    std::lock_guard const lock{mutex_};
    loaded_.restartRequired = value;
}

ChannelConfig ConfigStore::upsertChannel(std::string const& jsonText)
{
    std::lock_guard const change{changeMutex_};
    auto loaded = snapshot();
    std::string error;
    auto const root = json::parse(jsonText, &error);
    if (!error.empty())
    {
        throw ConfigError(error);
    }
    auto id = json::fieldString(root, "id", "");
    ChannelConfig const* previous = nullptr;
    if (!id.empty())
    {
        for (auto const& channel : loaded.config.channels)
        {
            if (channel.id == id)
            {
                previous = &channel;
                break;
            }
        }
    }
    auto updated = channelFromJson(jsonText, previous);
    if (updated.id.empty())
    {
        int n = 1;
        while (true)
        {
            auto const candidate = "ch" + std::to_string(n++);
            bool used = false;
            for (auto const& channel : loaded.config.channels)
            {
                if (channel.id == candidate)
                {
                    used = true;
                    break;
                }
            }
            if (!used)
            {
                updated.id = candidate;
                if (updated.label.empty())
                {
                    updated.label = candidate;
                }
                break;
            }
        }
    }
    if (updated.srt.mode != "caller" && updated.srt.localPort == 0)
    {
        auto const assigned = assignListenerPort(loaded.config, updated);
        if (assigned.empty())
        {
            throw ConfigError("no free port in SRT_PORT_RANGE");
        }
        updated.srt.localPort = std::stoi(assigned);
    }
    auto next = loaded.config;
    bool replaced = false;
    for (auto& channel : next.channels)
    {
        if (channel.id == updated.id)
        {
            channel = updated;
            replaced = true;
            break;
        }
    }
    if (!replaced)
    {
        next.channels.push_back(updated);
    }
    validateConfig(next);
    refuseNewBadPassphrases(next, loaded.config);
    loaded.config = std::move(next);
    commit(std::move(loaded));
    return updated;
}

bool ConfigStore::removeChannel(std::string const& id)
{
    std::lock_guard const change{changeMutex_};
    auto loaded = snapshot();
    auto& channels = loaded.config.channels;
    auto const before = channels.size();
    channels.erase(std::remove_if(channels.begin(), channels.end(), [&](ChannelConfig const& channel) { return channel.id == id; }), channels.end());
    if (channels.size() == before)
    {
        return false;
    }
    commit(std::move(loaded));
    return true;
}

void ConfigStore::replaceGlobals(std::map<std::string, std::string> const& values)
{
    std::lock_guard const change{changeMutex_};
    auto const now = snapshot();
    std::map<std::string, std::string> fileValues = {
        {"HOST_ID", now.config.hostId},
        {"MXL_DOMAIN_SCAN_PATH", now.config.mxlDomainScanPath},
        {"MXL_OUTPUT_DOMAIN_DIR", now.config.mxlOutputDomainDir},
        {"MXL_OUTPUT_DOMAIN_ID", now.config.mxlOutputDomainId},
        {"DECODER", now.config.decoder},
        {"ENCODER", now.config.encoder},
        {"SRT_PORT_RANGE", std::to_string(now.config.srtPortMin) + "-" + std::to_string(now.config.srtPortMax)},
        {"NMOS_REGISTRY_ADDRESS", now.config.nmosRegistryAddress},
        {"NMOS_REGISTRY_PORT", std::to_string(now.config.nmosRegistryPort)},
        {"NMOS_QUERY_ADDRESS", now.config.nmosQueryAddress},
        {"NMOS_QUERY_PORT", std::to_string(now.config.nmosQueryPort)},
        {"NMOS_DNS_SD", now.config.nmosDnsSd ? "true" : "false"},
        {"NMOS_PORT", std::to_string(now.config.nmosPort)},
        {"NMOS_SEED", now.config.nmosSeed},
        {"NMOS_LABEL", now.config.nmosLabel},
        {"NMOS_TAGS", now.config.nmosTagsJson},
        {"WEB_PORT", std::to_string(now.config.webPort)},
        {"WIDGET_FRAME_ANCESTORS", now.config.widgetFrameAncestors},
        {"LOG_LEVEL", now.config.logLevel},
        {"NMOS_HOST_ADDRESS", now.config.hostAddress},
        {"SRTGW_PUBLIC_IP", now.config.hostAddress},
        {"SRT_PEER_URL_HOST", now.config.peerUrlHost},
        {"MXL_HISTORY_DURATION_MS", std::to_string(now.config.historyDurationNs / 1000000)},
        {"SRTGW_HISTORY_DURATION_NS", std::to_string(now.config.historyDurationNs)},
        {"STATE_DIR", now.config.stateDir},
        {"SHUTDOWN_TIMEOUT_S", std::to_string(now.config.shutdownTimeoutS)},
        {"MXL_CLEANUP_ON_EXIT", now.config.cleanupOnExit ? "true" : "false"},
    };
    // Only a changed value needs a restart, and only once the change is accepted.
    bool restart = now.restartRequired;
    for (auto const& key : globalKeys())
    {
        auto const it = values.find(key);
        if (it != values.end())
        {
            if (isRestartKey(key) && it->second != fileValues[key])
            {
                restart = true;
            }
            fileValues[key] = it->second;
        }
    }
    for (char const* key : {"NMOS_HOST_ADDRESS", "SRTGW_PUBLIC_IP"})
    {
        // Not set by anybody, and not by this change: stays the address found on this host.
        if (now.origin.at("NMOS_HOST_ADDRESS") == ValueOrigin::Default && fileValues[key] == now.config.hostAddress)
        {
            fileValues.erase(key);
        }
    }
    std::string channels = "[";
    bool first = true;
    for (auto const& channel : now.config.channels)
    {
        if (!first)
        {
            channels += ",";
        }
        first = false;
        channels += channelToJson(channel, true);
    }
    channels += "]";
    auto reloaded = loadFromSources(fileValues, channels, now.env);
    reloaded.config.configFile = now.config.configFile;
    reloaded.restartRequired = restart;
    if (values.count("LOG_LEVEL") != 0)
    {
        // Also when the environment has one: applies until the restart.
        auto level = values.at("LOG_LEVEL");
        std::transform(level.begin(), level.end(), level.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        reloaded.config.logLevel = level;
        validateConfig(reloaded.config);
    }
    commit(std::move(reloaded));
}

void ConfigStore::importJson(std::string const& text)
{
    std::map<std::string, std::string> globals;
    std::string channels;
    std::string error;
    auto const root = json::parse(text, &error);
    if (!error.empty() || !root.is<picojson::object>())
    {
        throw ConfigError("import is not a JSON object");
    }
    for (auto const& key : globalKeys())
    {
        if (!json::has(root, key))
        {
            continue;
        }
        auto const value = json::field(root, key);
        if (value && (value->is<picojson::object>() || value->is<picojson::array>()))
        {
            globals[key] = value->serialize();
        }
        else
        {
            globals[key] = json::fieldString(root, key, "");
        }
    }
    std::lock_guard const change{changeMutex_};
    auto const now = snapshot();
    if (json::has(root, "channels"))
    {
        auto sent = *json::field(root, "channels");
        if (!sent.is<picojson::array>())
        {
            throw ConfigError("channels must be an array");
        }
        // An export without secrets leaves the passphrases out: a channel that exists keeps its own.
        // Before the load, whose validation wants one for an internet exposure.
        for (auto& item : sent.get<picojson::array>())
        {
            for (auto const& old : now.config.channels)
            {
                if (item.is<picojson::object>() && old.id == json::fieldString(item, "id", ""))
                {
                    keepPassphrase(item, "srt", old.srt.passphrase);
                    if (json::has(item, "backup"))
                    {
                        keepPassphrase(item.get<picojson::object>()["backup"], "endpoint", old.backup.endpoint.passphrase);
                    }
                }
            }
        }
        channels = sent.serialize();
    }
    auto reloaded = loadFromSources(globals, channels, now.env);
    refuseNewBadPassphrases(reloaded.config, now.config);
    reloaded.config.configFile = now.config.configFile;
    reloaded.restartRequired = true;
    commit(std::move(reloaded));
}

void ConfigStore::importEnv(std::string const& text)
{
    std::map<std::string, std::string> values;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line))
    {
        if (line.empty() || line[0] == '#')
        {
            continue;
        }
        auto const eq = line.find('=');
        if (eq == std::string::npos)
        {
            continue;
        }
        values[line.substr(0, eq)] = line.substr(eq + 1);
    }
    replaceGlobals(values);
}

void ConfigStore::save() const
{
    std::lock_guard const change{changeMutex_};
    write(snapshot());
}

void ConfigStore::commit(LoadedConfig next)
{
    // A volume can hang here for long, and media threads read the config: so not under mutex_.
    write(next);
    std::lock_guard const lock{mutex_};
    loaded_ = std::move(next);
}

void ConfigStore::write(LoadedConfig const& loaded) const
{
    if (loaded.config.configFile.empty())
    {
        return;
    }
    std::string error;
    auto document = json::parse(configToJson(loaded, true), &error);
    if (loaded.origin.at("NMOS_HOST_ADDRESS") == ValueOrigin::Default)
    {
        // Found on this host: the next start, maybe on another one, looks again.
        document.get<picojson::object>().erase("NMOS_HOST_ADDRESS");
        document.get<picojson::object>().erase("SRTGW_PUBLIC_IP");
    }
    if (!replaceFile(loaded.config.configFile, document.serialize() + "\n", &error))
    {
        throw ConfigError(error);
    }
}
} // namespace srtgw
