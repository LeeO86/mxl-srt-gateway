#pragma once

#include "config/config.hpp"

#include <map>
#include <mutex>
#include <string>

namespace srtgw
{
class ConfigStore
{
public:
    explicit ConfigStore(LoadedConfig loaded);

    [[nodiscard]] LoadedConfig snapshot() const;
    [[nodiscard]] Config config() const;
    void setRestartRequired(bool value);
    ChannelConfig upsertChannel(std::string const& jsonText);
    bool removeChannel(std::string const& id);
    void replaceGlobals(std::map<std::string, std::string> const& values);
    void importJson(std::string const& text);
    void importEnv(std::string const& text);
    // The changes above save first and apply then: when the file cannot be written they throw and
    // nothing has changed.
    void save() const;

private:
    // Both with changeMutex_ held.
    void commit(LoadedConfig next);
    void write(LoadedConfig const& loaded) const;

    // One change at a time, with its save; taken before mutex_.
    mutable std::mutex changeMutex_;
    mutable std::mutex mutex_;
    LoadedConfig loaded_;
};
} // namespace srtgw
