#include "channel/runtime.hpp"
#include "config/store.hpp"
#include "mxl/domain.hpp"
#include "nmos/node.hpp"
#include "ops/api.hpp"
#include "srt/socket.hpp"
#include "ops/httpserver.hpp"
#include "util/logging.hpp"
#include "util/net.hpp"
#include "version.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <thread>

#include <pthread.h>
#include <sys/resource.h>

#if defined(SRTGW_HAS_UI)
#include "ops/webui_generated.hpp"
#endif

namespace
{
std::atomic<int> gSignal{0};
} // namespace

int main()
{
    using namespace srtgw;
    // Block termination signals here so every later thread inherits the mask,
    // then wait for one of them. Libraries (nmos-cpp, libsrt) must not be able
    // to swallow SIGTERM on whichever thread happens to receive it.
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGTERM);
    sigaddset(&signals, SIGINT);
    pthread_sigmask(SIG_BLOCK, &signals, nullptr);
    // Every MXL flow keeps one descriptor per grain (50 for 1 s at 50p) and every
    // NVDEC channel opens a CUDA device. Docker's default soft limit of 1024 runs
    // out at about 16 ingest channels, and the CUDA device then fails to open.
    rlimit files{};
    if (getrlimit(RLIMIT_NOFILE, &files) == 0 && files.rlim_cur < files.rlim_max)
    {
        files.rlim_cur = files.rlim_max;
        setrlimit(RLIMIT_NOFILE, &files);
    }
    std::thread([&signals] {
        int number = 0;
        if (sigwait(&signals, &number) == 0)
        {
            gSignal.store(number);
        }
    }).detach();
    try
    {
        auto env = environmentValues();
        std::map<std::string, std::string> fileValues;
        std::string channelsJson;
        std::string configPath;
        std::string moved;
        if (env.count("SRTGW_CONFIG_FILE") != 0)
        {
            configPath = env.at("SRTGW_CONFIG_FILE");
            moved = readConfigFile(configPath, &fileValues, &channelsJson);
        }
        auto loaded = loadFromSources(fileValues, channelsJson, env);
        loaded.config.configFile = configPath;
        log::setLevel(loaded.config.logLevel);
        log::info("starting", {{"version", kVersion}, {"mxl", kMxlRef}, {"web_port", std::to_string(loaded.config.webPort)}});
        if (env.count("SRTGW_CHANNELS_JSON") == 0) // else the channels of the file are not used
        {
            logMovedOverhead(moved);
        }
        if (!taiOffsetValid())
        {
            log::error("tai_offset_wrong", {{"detail", "CLOCK_TAI is not 37 s ahead of UTC on this host; the timing does not match other hosts"}});
        }
        auto const otherId = otherDomainId(loaded.config.mxlOutputDomainDir, loaded.config.mxlOutputDomainId);
        if (loaded.origin["MXL_OUTPUT_DOMAIN_ID"] != ValueOrigin::Default && !otherId.empty())
        {
            throw ConfigError("MXL_OUTPUT_DOMAIN_DIR " + loaded.config.mxlOutputDomainDir + " belongs to another domain: its domain_def.json has the id " + otherId +
                              ", MXL_OUTPUT_DOMAIN_ID is " + loaded.config.mxlOutputDomainId);
        }
        ConfigStore store(std::move(loaded));
        ChannelManager channels(store);
        channels.start();
        NmosNode nmos(store, channels);
        // A port that cannot be bound, with the channels running: exit 75. The SRT links are closed
        // first, as on a signal; without that the threads that wait for a peer never ended.
        auto const giveUp = [&] {
            interruptSrt();
            channels.stop();
            nmos.stop();
            cleanupSrt();
            std::cout.flush();
            std::cerr.flush();
            std::fflush(nullptr);
            std::_Exit(75);
        };
        try
        {
            nmos.start();
        }
        catch (std::exception const& ex)
        {
            log::error("nmos_start_failed", {{"port", std::to_string(store.config().nmosPort)}, {"error", ex.what()}});
            giveUp();
        }
        Api api(store, channels, [&nmos] { return nmos.summary(); }, [&nmos] { return nmos.registered(); },
            [&nmos] { return nmos.registeredOnce(); });
#if defined(SRTGW_HAS_UI)
        api.setIndex(std::string(webui::indexHtml()));
#endif
        HttpServer server;
        server.setHandler([&api](HttpRequest const& request) { return api.handle(request); });
        if (!server.start(store.config().webPort))
        {
            log::error("web_bind_failed", {{"port", std::to_string(store.config().webPort)}});
            giveUp();
        }
        log::info("web_listening", {{"port", std::to_string(server.port())}});
        std::atomic<bool> run{true};
        std::thread events([&] {
            while (run.load())
            {
                server.broadcast(channels.statusJson());
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
            }
        });
        while (gSignal.load() == 0)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        run.store(false);
        events.join();
        int const signal = gSignal.load();
        log::info("stopping", {{"signal", std::to_string(signal)}});
        auto const budget = std::chrono::seconds(std::max(1, store.config().shutdownTimeoutS));
        auto const deadline = std::chrono::steady_clock::now() + budget;
        interruptSrt();
        channels.stop();
        nmos.stop();
        if (store.config().cleanupOnExit)
        {
            removeOwnDomain(store.config().mxlOutputDomainDir, store.config().mxlOutputDomainId);
        }
        server.stop();
        cleanupSrt();
        if (std::chrono::steady_clock::now() > deadline)
        {
            log::warn("shutdown_timeout", {{"seconds", std::to_string(store.config().shutdownTimeoutS)}});
        }
        // Everything is stopped and released above. The process ends here without the exit-time
        // destructors: Ubuntu's libsrt 1.5.3 (gnutls) crashed in its own static teardown
        // (__cxa_finalize) after any SRT use, so a SIGTERM exited 139 instead of 143.
        std::cout.flush();
        std::cerr.flush();
        std::fflush(nullptr);
        std::_Exit(signal == SIGTERM ? 143 : (signal == 0 ? 0 : 128 + signal));
    }
    catch (ConfigError const& ex)
    {
        log::error("config_invalid", {{"error", ex.what()}});
        std::cerr << "{\"level\":\"error\",\"event\":\"config_invalid\",\"error\":\"" << log::jsonEscape(ex.what()) << "\"}\n";
        return 78;
    }
    catch (std::exception const& ex)
    {
        log::error("startup_failed", {{"error", ex.what()}});
        return 75;
    }
}
