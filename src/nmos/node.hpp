#pragma once

#include "channel/runtime.hpp"

#include <memory>
#include <string>

namespace srtgw
{
class NmosNode
{
public:
    NmosNode(ConfigStore& store, ChannelManager& channels);
    ~NmosNode();

    void start();
    void stop();
    [[nodiscard]] std::string summary() const;
    [[nodiscard]] bool running() const;
    // The Query API listed this node at the last look (once a second); false without a registry.
    [[nodiscard]] bool registered() const;
    // The node was registered at least once since the start, or no registry is configured.
    [[nodiscard]] bool registeredOnce() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace srtgw
