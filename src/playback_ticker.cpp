#include "playback_ticker.h"
#include "diagnostics.h"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace fasticc {

using PlaybackClock = std::chrono::steady_clock;

class PlaybackTickerScheduler {
public:
    static PlaybackTickerScheduler& Instance() {
        static PlaybackTickerScheduler scheduler;
        return scheduler;
    }

    bool Add(
        PlaybackTicker* owner,
        std::uint64_t generation,
        HWND target,
        UINT message,
        UINT intervalUs) {
        if (!owner || !target || message < WM_APP) return false;
        intervalUs = std::clamp<UINT>(intervalUs, 1000u, 33334u);
        EnsureThread();
        if (!worker_.joinable()) return false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            entries_.erase(
                std::remove_if(entries_.begin(), entries_.end(),
                    [&](const Entry& item) { return item.owner == owner; }),
                entries_.end());
            entries_.push_back(Entry{
                owner,
                generation,
                target,
                message,
                intervalUs,
                PlaybackClock::now() + std::chrono::microseconds(intervalUs)});
        }
        Wake();
        return true;
    }

    void Remove(PlaybackTicker* owner) noexcept {
        if (!owner) return;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            entries_.erase(
                std::remove_if(entries_.begin(), entries_.end(),
                    [&](const Entry& item) { return item.owner == owner; }),
                entries_.end());
        }
        Wake();
    }

private:
    struct Entry {
        PlaybackTicker* owner = nullptr;
        std::uint64_t generation = 0u;
        HWND target = nullptr;
        UINT message = 0u;
        UINT intervalUs = 16667u;
        PlaybackClock::time_point nextDue{};
    };

    PlaybackTickerScheduler() = default;
    ~PlaybackTickerScheduler() {
        stopping_.store(true, std::memory_order_release);
        Wake();
        if (worker_.joinable()) worker_.join();
    }

    void EnsureThread() {
        std::lock_guard<std::mutex> lock(startMutex_);
        if (worker_.joinable() || stopping_.load(std::memory_order_acquire)) return;
        wakeEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        timer_ = CreateWaitableTimerExW(
            nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!timer_) timer_ = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        if (!wakeEvent_ || !timer_) {
            if (timer_) { CloseHandle(timer_); timer_ = nullptr; }
            if (wakeEvent_) { CloseHandle(wakeEvent_); wakeEvent_ = nullptr; }
            return;
        }
        try {
            worker_ = std::thread([this]() { Run(); });
        } catch (...) {
            CloseHandle(timer_); timer_ = nullptr;
            CloseHandle(wakeEvent_); wakeEvent_ = nullptr;
        }
    }

    void Wake() noexcept {
        if (wakeEvent_) SetEvent(wakeEvent_);
    }

    void Run() {
        PrepareCurrentThreadCrashDiagnostics();
        while (!stopping_.load(std::memory_order_acquire)) {
            PlaybackClock::time_point nextDue{};
            bool haveNext = false;
            {
                // Keep owner access under the same mutex used by Remove().
                // PlaybackTicker::~PlaybackTicker() cannot return from Stop()
                // until this section has finished, so raw owner pointers cannot
                // become dangling while a due tick is being posted.
                std::lock_guard<std::mutex> lock(mutex_);
                const auto now = PlaybackClock::now();
                for (auto& entry : entries_) {
                    if (entry.nextDue <= now) {
                        const auto interval = std::chrono::microseconds(entry.intervalUs);
                        do { entry.nextDue += interval; } while (entry.nextDue <= now);
                        PlaybackTicker* owner = entry.owner;
                        if (owner && owner->running_.load(std::memory_order_acquire) &&
                            owner->generation_.load(std::memory_order_acquire) == entry.generation &&
                            !owner->messagePending_.exchange(true, std::memory_order_acq_rel)) {
                            if (!PostMessageW(
                                    entry.target,
                                    entry.message,
                                    static_cast<WPARAM>(entry.generation),
                                    0)) {
                                owner->messagePending_.store(false, std::memory_order_release);
                            }
                        }
                    }
                    if (!haveNext || entry.nextDue < nextDue) {
                        nextDue = entry.nextDue;
                        haveNext = true;
                    }
                }
            }

            if (stopping_.load(std::memory_order_acquire)) break;
            const HANDLE waits[2]{wakeEvent_, timer_};
            if (!haveNext) {
                WaitForSingleObject(wakeEvent_, INFINITE);
                continue;
            }
            auto remaining = nextDue - PlaybackClock::now();
            if (remaining <= PlaybackClock::duration::zero()) continue;
            const auto hundredNs = std::max<long long>(
                1ll,
                std::chrono::duration_cast<std::chrono::nanoseconds>(remaining).count() / 100ll);
            LARGE_INTEGER dueTime{};
            dueTime.QuadPart = -hundredNs;
            if (!SetWaitableTimer(timer_, &dueTime, 0, nullptr, nullptr, FALSE)) {
                WaitForSingleObject(wakeEvent_, 1u);
                continue;
            }
            // wakeEvent_ is auto-reset. A concurrent Add/Remove cannot be lost
            // between computing nextDue and waiting, unlike the former manual
            // reset + ResetEvent sequence.
            WaitForMultipleObjects(2, waits, FALSE, INFINITE);
            CancelWaitableTimer(timer_);
        }
        if (timer_) { CloseHandle(timer_); timer_ = nullptr; }
        if (wakeEvent_) { CloseHandle(wakeEvent_); wakeEvent_ = nullptr; }
    }

    std::mutex startMutex_;
    std::mutex mutex_;
    std::vector<Entry> entries_;
    std::thread worker_;
    HANDLE wakeEvent_ = nullptr;
    HANDLE timer_ = nullptr;
    std::atomic<bool> stopping_{false};
};

PlaybackTicker::~PlaybackTicker() {
    Stop();
}

bool PlaybackTicker::Start(HWND target, UINT message, UINT intervalMs) {
    const UINT clampedMs = std::clamp<UINT>(intervalMs, 1u, 33u);
    return StartUs(target, message, clampedMs * 1000u);
}

bool PlaybackTicker::StartUs(HWND target, UINT message, UINT intervalUs) {
    Stop();
    if (!target || message < WM_APP) return false;
    messagePending_.store(false, std::memory_order_release);
    const std::uint64_t generation = generation_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    running_.store(true, std::memory_order_release);
    if (!PlaybackTickerScheduler::Instance().Add(this, generation, target, message, intervalUs)) {
        running_.store(false, std::memory_order_release);
        return false;
    }
    return true;
}

void PlaybackTicker::Stop() {
    running_.store(false, std::memory_order_release);
    generation_.fetch_add(1u, std::memory_order_acq_rel);
    messagePending_.store(false, std::memory_order_release);
    PlaybackTickerScheduler::Instance().Remove(this);
}

bool PlaybackTicker::Acknowledge(std::uint64_t generation) noexcept {
    if (generation == 0u || generation_.load(std::memory_order_acquire) != generation ||
        !running_.load(std::memory_order_acquire)) {
        return false;
    }
    messagePending_.store(false, std::memory_order_release);
    return true;
}

}  // namespace fasticc
