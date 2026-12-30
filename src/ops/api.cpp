#include "ops/api.hpp"

#include "ops/widgets.hpp"
#include "srt/url.hpp"
#include "util/jsonutil.hpp"
#include "util/logging.hpp"
#include "util/net.hpp"
#include "version.hpp"

#include <sstream>

namespace srtgw
{
namespace
{
HttpResponse text(int status, std::string body, std::string const& type = "application/json; charset=utf-8")
{
    HttpResponse response;
    response.status = status;
    response.contentType = type;
    response.body = std::move(body);
    return response;
}

std::vector<std::string> parts(std::string const& path)
{
    std::vector<std::string> out;
    std::stringstream stream(path);
    std::string item;
    while (std::getline(stream, item, '/'))
    {
        if (!item.empty())
        {
            out.push_back(item);
        }
    }
    return out;
}

// The answer with what was not done, if there is any: a key of a newer version or a typing error is
// accepted as before, but no longer without a word.
std::string withWarnings(std::string const& body, std::vector<std::string> warnings, std::vector<std::string> const& unknown)
{
    for (auto const& key : unknown)
    {
        warnings.push_back("unknown key " + key + ": ignored");
    }
    if (warnings.empty())
    {
        return body;
    }
    std::string error;
    auto document = json::parse(body, &error);
    document.get<picojson::object>()["warnings"] = json::stringList(warnings);
    for (auto const& warning : warnings)
    {
        log::warn("config_not_applied", {{"detail", warning}});
    }
    return document.serialize();
}
} // namespace

Api::Api(ConfigStore& store, ChannelManager& channels, std::function<std::string()> nmosSummary, std::function<bool()> nmosRegistered,
    std::function<bool()> nmosRegisteredOnce)
    : store_(store)
    , channels_(channels)
    , nmosSummary_(std::move(nmosSummary))
    , nmosRegistered_(std::move(nmosRegistered))
    , nmosRegisteredOnce_(std::move(nmosRegisteredOnce))
{
    indexHtml_ = "<!doctype html><meta charset=utf-8><title>mxl-srt-gateway</title><body style=\"font-family:sans-serif;background:#111;color:#eee\"><h1>mxl-srt-gateway</h1><p>API is at <a href=\"/api/v1/status\">/api/v1/status</a>.</p></body>";
}

void Api::setIndex(std::string html)
{
    if (!html.empty())
    {
        indexHtml_ = std::move(html);
    }
}

namespace
{
// ?key=1 or ?key=true, as a whole parameter.
bool queryFlag(std::string const& query, std::string const& key)
{
    auto const all = "&" + query + "&";
    return all.find("&" + key + "=1&") != std::string::npos || all.find("&" + key + "=true&") != std::string::npos;
}
} // namespace

HttpResponse Api::handle(HttpRequest const& request) const
{
    try
    {
        if (request.path == "/" || request.path == "/index.html")
        {
            return text(200, indexHtml_, "text/html; charset=utf-8");
        }
        if (isWidgetPath(request.path))
        {
            return widgetResponse(store_.config(), request, request.header("Origin"), indexHtml_);
        }
        if (request.path == "/livez")
        {
            auto const stalled = channels_.stalledThread();
            return stalled.empty() ? text(200, "ok\n", "text/plain") : text(503, "media thread stalled for more than 10 s: " + stalled + "\n", "text/plain");
        }
        if (request.path == "/readyz")
        {
            // A registry lost later does not take the web access away: once registered is enough.
            bool const channelsReady = channels_.ready();
            bool const registeredOnce = nmosRegisteredOnce_();
            bool const registered = nmosRegistered_();
            auto const flag = [](bool value) { return value ? "true" : "false"; };
            std::string body = std::string("{\"ready\":") + flag(channelsReady && registeredOnce) + ",\"channels\":" + flag(channelsReady) +
                               ",\"registered\":" + flag(registered || store_.config().nmosRegistryAddress.empty()) +
                               ",\"nmos_registered\":" + flag(registered) + ",\"timing_trusted\":" + flag(taiOffsetValid());
            if (!channelsReady || !registeredOnce)
            {
                body += std::string(",\"reason\":\"") + (channelsReady ? "not registered with the NMOS registry yet" : "output flows not created yet") + "\"";
            }
            return text(channelsReady && registeredOnce ? 200 : 503, body + "}\n");
        }
        if (request.path == "/statusz")
        {
            return text(200, channels_.statusJson());
        }
        if (request.path == "/metrics")
        {
            auto metrics = channels_.metrics();
            metrics.nmosRegistered = nmosRegistered_();
            metrics.timingTrusted = taiOffsetValid();
            return text(200, renderMetrics(metrics), "text/plain; version=0.0.4");
        }
        auto const path = parts(request.path);
        if (path.size() >= 2 && path[0] == "api" && path[1] == "v1")
        {
            if (path.size() == 3 && path[2] == "status" && request.method == "GET")
            {
                return text(200, channels_.statusJson());
            }
            if (path.size() == 3 && path[2] == "nmos" && request.method == "GET")
            {
                return text(200, nmosSummary_ ? nmosSummary_() : "{}");
            }
            if (path.size() == 3 && path[2] == "info" && request.method == "GET")
            {
                return text(200, infoJson(store_.config()));
            }
            if (path.size() == 3 && path[2] == "domains" && request.method == "GET")
            {
                auto const config = store_.config();
                return text(200, domainsJson(scanDomains(config.mxlDomainScanPath), config.mxlOutputDomainId));
            }
            if (path.size() == 3 && path[2] == "config")
            {
                if (request.method == "GET")
                {
                    return text(200, configToJson(store_.snapshot(), false));
                }
                if (request.method == "PUT")
                {
                    std::string error;
                    auto const root = json::parse(request.body, &error);
                    if (!error.empty() || !root.is<picojson::object>())
                    {
                        return text(400, "{\"error\":\"invalid json\"}");
                    }
                    std::map<std::string, std::string> values;
                    std::set<std::string> resets;
                    for (auto const& key : globalKeys())
                    {
                        if (json::has(root, key))
                        {
                            values[key] = json::fieldString(root, key, "");
                        }
                        else if (root.contains(key))
                        {
                            resets.insert(key); // null
                        }
                    }
                    auto const warnings = store_.replaceGlobals(values, resets);
                    log::setLevel(store_.config().logLevel);
                    return text(200, withWarnings(configToJson(store_.snapshot(), false), warnings, unknownConfigKeys(request.body)));
                }
            }
            if (path.size() == 4 && path[2] == "config" && path[3] == "export" && request.method == "GET")
            {
                bool const secrets = queryFlag(request.query, "secrets");
                if (request.query.find("format=env") != std::string::npos)
                {
                    return text(200, configToEnv(store_.config()), "text/plain; charset=utf-8");
                }
                // Only here: the saved configuration file does not have them.
                std::string error;
                auto document = json::parse(configToJson(store_.snapshot(), secrets), &error);
                document.get<picojson::object>()["connections"] = channels_.connections();
                return text(200, document.serialize());
            }
            if (path.size() == 4 && path[2] == "config" && path[3] == "import" && request.method == "POST")
            {
                bool const connections = queryFlag(request.query, "connections");
                std::string error;
                auto const document = connections ? json::parse(request.body, &error) : picojson::value();
                if (auto const wrong = connections ? ChannelManager::checkConnections(document) : ""; !wrong.empty())
                {
                    return text(400, "{\"error\":\"" + log::jsonEscape(wrong) + "\"}");
                }
                std::vector<std::string> warnings;
                std::vector<std::string> unknown;
                if (!request.body.empty() && request.body.front() != '{' && request.body.front() != '[')
                {
                    warnings = store_.importEnv(request.body);
                }
                else
                {
                    warnings = store_.importJson(request.body);
                    unknown = unknownConfigKeys(request.body);
                }
                log::setLevel(store_.config().logLevel);
                if (connections)
                {
                    channels_.setConnections(document);
                }
                return text(200, withWarnings(configToJson(store_.snapshot(), false), warnings, unknown));
            }
            if (path.size() == 3 && path[2] == "channels" && request.method == "GET")
            {
                std::ostringstream out;
                out << "{\"channels\":[";
                bool first = true;
                for (auto const& channel : store_.config().channels)
                {
                    if (!first)
                    {
                        out << ',';
                    }
                    first = false;
                    out << channelToJson(channel, false);
                }
                out << "]}";
                return text(200, out.str());
            }
            if (path.size() == 3 && path[2] == "channels" && request.method == "POST")
            {
                auto const channel = store_.upsertChannel(request.body);
                return text(200, withWarnings(channelToJson(channel, false), {}, unknownChannelKeys(request.body)));
            }
            if (path.size() >= 4 && path[2] == "channels")
            {
                auto const& id = path[3];
                if (path.size() == 4 && request.method == "GET")
                {
                    for (auto const& channel : store_.config().channels)
                    {
                        if (channel.id == id)
                        {
                            return text(200, channelToJson(channel, false));
                        }
                    }
                    return text(404, "{\"error\":\"not found\"}");
                }
                if (path.size() == 4 && request.method == "PUT")
                {
                    std::string body = request.body;
                    std::string error;
                    auto root = json::parse(body, &error);
                    if (error.empty() && root.is<picojson::object>() && !json::has(root, "id"))
                    {
                        root.get<picojson::object>()["id"] = picojson::value(id);
                        body = root.serialize();
                    }
                    auto const channel = store_.upsertChannel(body);
                    return text(200, withWarnings(channelToJson(channel, false), {}, unknownChannelKeys(body)));
                }
                if (path.size() == 4 && request.method == "DELETE")
                {
                    if (!store_.removeChannel(id))
                    {
                        return text(404, "{\"error\":\"not found\"}");
                    }
                    return text(200, "{\"deleted\":true}");
                }
                if (path.size() == 5 && path[4] == "status" && request.method == "GET")
                {
                    return text(200, channels_.channelJson(id, true));
                }
                if (path.size() == 5 && path[4] == "stats" && request.method == "GET")
                {
                    return text(200, channels_.channelJson(id, true));
                }
                if (path.size() == 5 && path[4] == "peer-url" && request.method == "GET")
                {
                    // Like the config export: the passphrase only on an explicit ?secrets=1.
                    bool const secrets = queryFlag(request.query, "secrets");
                    auto const config = store_.config();
                    for (auto const& channel : config.channels)
                    {
                        if (channel.id == id)
                        {
                            return text(200, std::string("{\"peer_url\":\"") + log::jsonEscape(peerUrl(channel.srt, config.hostAddress, secrets, config.peerUrlHost))
                                    + "\",\"passphrase_set\":" + (channel.srt.passphrase.empty() ? "false" : "true") + "}");
                        }
                    }
                    return text(404, "{\"error\":\"not found\"}");
                }
                if (path.size() == 5 && path[4] == "thumbnail" && request.method == "GET")
                {
                    auto const jpeg = channels_.thumbnail(id);
                    if (jpeg.empty())
                    {
                        return text(404, "no thumbnail", "text/plain");
                    }
                    return text(200, std::string(reinterpret_cast<char const*>(jpeg.data()), jpeg.size()), "image/jpeg");
                }
                if (path.size() == 5 && path[4] == "matrix" && request.method == "PUT")
                {
                    ChannelConfig existing;
                    bool have = false;
                    for (auto const& channel : store_.config().channels)
                    {
                        if (channel.id == id)
                        {
                            existing = channel;
                            have = true;
                        }
                    }
                    if (!have)
                    {
                        return text(404, "{\"error\":\"not found\"}");
                    }
                    auto body = json::parse(request.body, nullptr);
                    std::string patch = std::string("{\"id\":\"") + id + "\"";
                    if (json::has(body, "preset") || json::has(body, "audio_preset"))
                    {
                        patch += ",\"audio_preset\":\"" + json::fieldString(body, "preset", json::fieldString(body, "audio_preset", "sequential")) + "\"";
                    }
                    if (json::has(body, "audio_outputs"))
                    {
                        patch += ",\"audio_outputs\":" + json::field(body, "audio_outputs")->serialize();
                    }
                    if (json::has(body, "egress"))
                    {
                        patch += ",\"egress\":" + json::field(body, "egress")->serialize();
                    }
                    else if (json::has(body, "audio_tracks"))
                    {
                        patch += ",\"egress\":{\"audio_tracks\":" + json::field(body, "audio_tracks")->serialize() + "}";
                    }
                    else if (json::has(body, "egress_preset"))
                    {
                        patch += ",\"egress\":{\"audio_preset\":\"" + json::fieldString(body, "egress_preset", "8x-stereo-aac") + "\"}";
                    }
                    patch += "}";
                    auto const channel = store_.upsertChannel(patch);
                    (void)existing;
                    return text(200, channelToJson(channel, false));
                }
                if (path.size() == 5 && path[4] == "route" && request.method == "POST")
                {
                    std::string error;
                    auto const body = json::parse(request.body, &error);
                    bool valid = error.empty() && body.is<picojson::object>();
                    for (char const* key : {"video_active", "audio_active"})
                    {
                        auto const value = json::field(body, key);
                        valid = valid && (!value || value->is<bool>());
                    }
                    for (char const* key : {"video_domain", "video_flow", "audio_domain", "audio_flow"})
                    {
                        auto const value = json::field(body, key);
                        valid = valid && (!value || value->is<std::string>());
                    }
                    if (!valid)
                    {
                        return text(400, "{\"error\":\"a route is a JSON object: *_active true or false, *_domain and *_flow strings\"}");
                    }
                    FlowRoute video;
                    video.active = json::fieldBool(body, "video_active", true);
                    video.domainId = json::fieldString(body, "video_domain", "");
                    video.flowId = json::fieldString(body, "video_flow", "");
                    FlowRoute audio;
                    audio.active = json::fieldBool(body, "audio_active", video.active);
                    audio.domainId = json::fieldString(body, "audio_domain", video.domainId);
                    audio.flowId = json::fieldString(body, "audio_flow", "");
                    if (!video.flowId.empty())
                    {
                        channels_.setRoute(id, true, video);
                    }
                    if (!audio.flowId.empty())
                    {
                        channels_.setRoute(id, false, audio);
                    }
                    return text(200, channels_.channelJson(id, true));
                }
            }
        }
        return text(404, "{\"error\":\"not found\"}");
    }
    catch (ConfigError const& ex)
    {
        return text(400, std::string("{\"error\":\"") + log::jsonEscape(ex.what()) + "\"}");
    }
    catch (std::exception const& ex)
    {
        return text(500, std::string("{\"error\":\"") + log::jsonEscape(ex.what()) + "\"}");
    }
    (void)kVersion;
}
} // namespace srtgw
