#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>

namespace fasticc {

// Lightweight client of one process-wide high-resolution scheduler. Multiple
// UI animations no longer create one waitable-timer thread each. Messages carry
// a generation token so a queued tick from an older animation cannot affect a
// newly-started one.
class PlaybackTicker {
public:
    PlaybackTicker() = default;
    ~PlaybackTicker();

    PlaybackTicker(const PlaybackTicker&) = delete;
    PlaybackTicker& operator=(const PlaybackTicker&) = delete;

    bool Start(HWND target, UINT message, UINT intervalMs);
    bool StartUs(HWND target, UINT message, UINT intervalUs);
    void Stop();
    bool Acknowledge(std::uint64_t generation) noexcept;
    bool Running() const noexcept { return running_.load(std::memory_order_acquire); }

private:
    friend class PlaybackTickerScheduler;

    std::atomic<bool> running_{false};
    std::atomic<bool> messagePending_{false};
    std::atomic<std::uint64_t> generation_{1u};
};

}  // namespace fasticc
