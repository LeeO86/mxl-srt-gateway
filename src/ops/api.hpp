#pragma once

#include "channel/runtime.hpp"
#include "ops/httpserver.hpp"

#include <functional>
#include <string>

namespace srtgw
{
class Api
{
public:
    Api(ConfigStore& store, ChannelManager& channels, std::function<std::string()> nmosSummary, std::function<bool()> nmosRegistered,
        std::function<bool()> nmosRegisteredOnce);

    void setIndex(std::string html);
    HttpResponse handle(HttpRequest const& request) const;

private:
    ConfigStore& store_;
    ChannelManager& channels_;
    std::function<std::string()> nmosSummary_;
    std::function<bool()> nmosRegistered_;
    std::function<bool()> nmosRegisteredOnce_;
    std::string indexHtml_;
};
} // namespace srtgw
