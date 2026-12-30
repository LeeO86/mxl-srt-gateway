#pragma once

#include "config/config.hpp"
#include "srt/access.hpp"
#include "util/logging.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace srtgw
{
struct SrtStats
{
    double rttMs = 0;
    std::uint64_t pktLoss = 0;
    std::uint64_t pktRetrans = 0;
    std::uint64_t pktDrop = 0;
    double bitrateBps = 0;
    double bufferMs = 0;
    bool connected = false;
    std::string peer;
    std::string streamId;
};

void interruptSrt();
// Ends SRT (srt_cleanup) once every link is gone: the last step of a shutdown.
void cleanupSrt();
bool srtInterrupted();

class SrtLink
{
public:
    SrtLink();
    ~SrtLink();

    SrtLink(SrtLink const&) = delete;
    SrtLink& operator=(SrtLink const&) = delete;

    // `sendBps`: the rate of the stream this link sends (an egress); 0: it receives.
    void configure(SrtEndpointConfig config, std::string channelId, std::int64_t sendBps = 0);
    bool establish(std::atomic<bool> const& stop, AttemptLimiter& limiter);
    void closeData();
    void closeAll();
    int recv(std::uint8_t* data, int size);
    int send(std::uint8_t const* data, int size);
    void rejectPending(AttemptLimiter& limiter);
    // Listener with a connected peer: another caller is waiting to be accepted.
    [[nodiscard]] bool hasPendingCaller() const;
    // Listener: accepts the waiting caller and, when it passes the access checks, drops the
    // connected peer for it (true). A caller that fails them is rejected as `second_peer` and the
    // peer stays.
    bool takeOverPending(AttemptLimiter& limiter);
    [[nodiscard]] SrtStats stats() const;
    [[nodiscard]] bool connected() const;
    // Caller and rendezvous: the failed connect attempts and the last one's reason.
    [[nodiscard]] ConnectFailure failures() const;

private:
    bool openSocket(bool listener);
    bool acceptOne(std::atomic<bool> const& stop, AttemptLimiter& limiter);
    // Accepts a queued caller and runs the access checks; the socket, or -1 when there was none or
    // it was rejected (logged with `rejectAs` or the check's reason, and counted).
    int acceptChecked(AttemptLimiter& limiter, char const* rejectAs, std::string* peerText, std::string* streamId);
    void applyOptions(int fd, bool caller) const;
    // `failedAttempts` (a caller's failed attempts in a row) is logged when it is not 0.
    void logReject(std::string const& peer, std::string const& reason, std::string const& check = "", bool warn = true,
        std::uint64_t failedAttempts = 0) const;
    // A failed connect attempt: recorded, and logged as `event` at warn when it is the first one or
    // its reason changed, else at debug (ConnectFailures).
    void failAttempt(std::string const& event, std::string const& detail, std::vector<log::Field> fields);

    SrtEndpointConfig config_;
    std::string channelId_;
    std::int64_t sendBps_ = 0;
    int listenFd_ = -1;
    // The listener's epoll, for the socket's life: SRT signals a queued caller only to the epolls
    // that hold the listener when it arrives, so an epoll made later never saw a caller that came
    // while the last connection was still up, and that caller was never accepted.
    int listenEid_ = -1;
    int dataFd_ = -1;
    mutable std::mutex mutex_;
    SrtStats stats_;
    ConnectFailures failures_;
};
} // namespace srtgw
