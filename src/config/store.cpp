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

std::vector<std::string> ConfigStore::replaceGlobals(std::map<std::string, std::string> const& values, std::set<std::string> const& resets)
{
    std::lock_guard const change{changeMutex_};
    auto const now = snapshot();
    std::vector<std::string> warnings;
    auto current = globalValues(now.config);
    auto fileValues = savedValues(now);
    for (auto const& key : globalKeys())
    {
        auto const it = values.find(key);
        bool const reset = resets.count(key) != 0;
        if (it == values.end() && !reset)
        {
            continue;
        }
        if (now.origin.at(mainName(key)) == ValueOrigin::Env)
        {
            // An import of the own export has every setting: only a real change is worth a word.
            if (key != "LOG_LEVEL" && (reset || current[key] != it->second))
            {
                warnings.push_back(key + " is set by the environment: not changed");
            }
            continue;
        }
        if (!reset && mainName(key) == "NMOS_HOST_ADDRESS" && now.origin.at("NMOS_HOST_ADDRESS") == ValueOrigin::Default && it->second == current[key])
        {
            // The address found on this host, from the own export: still not set by anybody.
            continue;
        }
        if (reset)
        {
            // With its other names.
            std::erase_if(fileValues, [&](auto const& item) { return mainName(item.first) == mainName(key); });
        }
        else
        {
            fileValues[key] = it->second;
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
    if (values.count("LOG_LEVEL") != 0)
    {
        // Also when the environment has one: applies until the restart.
        auto level = values.at("LOG_LEVEL");
        std::transform(level.begin(), level.end(), level.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        reloaded.config.logLevel = level;
        validateConfig(reloaded.config);
    }
    reloaded.restartRequired = now.restartRequired || needsRestart(now.config, reloaded.config);
    commit(std::move(reloaded));
    return warnings;
}

std::vector<std::string> ConfigStore::importJson(std::string const& text)
{
    std::map<std::string, std::string> globals;
    std::string channels;
    std::string error;
    auto root = json::parse(text, &error);
    if (!error.empty() || !root.is<picojson::object>())
    {
        throw ConfigError("import is not a JSON object");
    }
    auto const moved = moveOldOverhead(root);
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
    // What the environment has is not taken from the document, not even for later.
    std::vector<std::string> warnings;
    auto current = globalValues(now.config);
    std::erase_if(globals, [&](auto const& item) {
        bool const env = now.origin.at(mainName(item.first)) == ValueOrigin::Env;
        if (env && current[item.first] != item.second)
        {
            warnings.push_back(item.first + " is set by the environment: not changed");
        }
        return env;
    });
    for (auto const& item : now.file)
    {
        if (now.origin.at(mainName(item.first)) == ValueOrigin::Env)
        {
            globals.insert(item);
        }
    }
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
    reloaded.restartRequired = now.restartRequired || needsRestart(now.config, reloaded.config);
    commit(std::move(reloaded));
    logMovedOverhead(moved);
    return warnings;
}

std::vector<std::string> ConfigStore::importEnv(std::string const& text)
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
    auto warnings = replaceGlobals(values);
    auto const keys = globalKeys();
    for (auto const& item : values)
    {
        if (std::find(keys.begin(), keys.end(), item.first) == keys.end())
        {
            warnings.push_back("unknown key " + item.first + ": ignored");
        }
    }
    return warnings;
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
    auto& object = document.get<picojson::object>();
    auto const values = savedValues(loaded);
    for (auto const& key : globalKeys())
    {
        auto const it = values.find(key);
        if (it == values.end())
        {
            object.erase(key);
        }
        else if (loaded.origin.at(mainName(key)) == ValueOrigin::Env)
        {
            object[key] = picojson::value(it->second);
        }
    }
    if (!replaceFile(loaded.config.configFile, document.serialize() + "\n", &error))
    {
        throw ConfigError(error);
    }
}
} // namespace srtgw
