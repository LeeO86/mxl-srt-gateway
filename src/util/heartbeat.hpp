#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace srtgw
{
// Written by a media thread in every turn of its loop and read by /livez.
class Heartbeat
{
public:
    static constexpr std::int64_t kLimitMs = 10000;

    // The loop runs and moved now.
    void beat() { last_.store(now()); }
    // Moved within a turn; nothing before the loop.
    void touch()
    {
        if (last_.load() != 0)
        {
            beat();
        }
    }
    // The loop has ended.
    void end() { last_.store(0); }
    // The loop runs and has not moved for the limit.
    [[nodiscard]] bool stalled(std::int64_t limitMs = kLimitMs) const
    {
        auto const last = last_.load();
        return last != 0 && now() - last > limitMs;
    }

private:
    // Never 0, which means "not in its loop".
    static std::int64_t now()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() + 1;
    }
    std::atomic<std::int64_t> last_{0};
};
} // namespace srtgw
