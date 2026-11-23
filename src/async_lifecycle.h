#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fasticc {

enum class HeavyAdmissionLane : std::uint8_t {
    RecipePreview,
    RecipeSave,
    CompareDetail,
    Compression,
    WebpPrepare,
    OcrRegional
};

// Request-scoped, opt-in diagnostics for controlled production measurements.
// This record observes admission only; it does not own cancellation, request
// generations, terminal delivery, leases, or shutdown decisions.
struct ControlledAdmissionObservation {
    explicit ControlledAdmissionObservation(HeavyAdmissionLane laneValue) noexcept
        : lane(laneValue) {}

    const HeavyAdmissionLane lane;
    std::atomic<std::uint64_t> checks{0u};
    std::atomic<bool> entered{false};
    std::atomic<bool> finished{false};
    std::atomic<bool> acquired{false};
    std::atomic<bool> businessStarted{false};
    std::atomic<bool> comInitEntered{false};
    std::atomic<std::uint32_t> threadId{0u};

    std::atomic<std::int64_t> waitNanoseconds{0};
    std::atomic<bool> waitAvailable{false};

    // FILETIME values use 100 ns units. Store both endpoints so callers can
    // report the measured delta without losing the raw observations.
    std::atomic<std::uint64_t> userCpu100nsBefore{0u};
    std::atomic<std::uint64_t> userCpu100nsAfter{0u};
    std::atomic<std::uint64_t> kernelCpu100nsBefore{0u};
    std::atomic<std::uint64_t> kernelCpu100nsAfter{0u};
    std::atomic<bool> threadCpuAvailable{false};

    std::atomic<std::uint64_t> cyclesBefore{0u};
    std::atomic<std::uint64_t> cyclesAfter{0u};
    std::atomic<bool> cyclesAvailable{false};

    std::atomic<std::uint64_t> contextSwitchesBefore{0u};
    std::atomic<std::uint64_t> contextSwitchesAfter{0u};
    // The Windows SDK's public SYSTEM_THREAD_INFORMATION omits a context
    // switch count. Keep this false unless a caller supplies a separately
    // verified source; this helper does not infer private NT structure fields.
    std::atomic<bool> contextSwitchesAvailable{false};
    std::atomic<bool> threadIdAvailable{false};
};

// Lightweight condition-variable-backed mutex supporting microsecond-latency
// wakeup on unlock or explicit cancellation, with a bounded fallback wait_for
// for non-notifying cancellation predicates. Implements Lockable so it works
// natively with std::unique_lock<CancellableMutex>.
class CancellableMutex {
public:
    CancellableMutex() = default;
    CancellableMutex(const CancellableMutex&) = delete;
    CancellableMutex& operator=(const CancellableMutex&) = delete;

    void lock() {
        std::unique_lock<std::mutex> guard(mutex_);
        cv_.wait(guard, [this]() { return !locked_; });
        locked_ = true;
    }

    bool try_lock() {
        std::lock_guard<std::mutex> guard(mutex_);
        if (locked_) return false;
        locked_ = true;
        return true;
    }

    void unlock() {
        {
            std::lock_guard<std::mutex> guard(mutex_);
            locked_ = false;
        }
        cv_.notify_one();
    }

    // Wake all waiting contenders after an external cancellation flag changes.
    void NotifyCancel() noexcept {
        {
            std::lock_guard<std::mutex> guard(mutex_);
        }
        cv_.notify_all();
    }

    template <typename Cancelled>
    bool AcquireRaw(
        Cancelled&& cancelled,
        std::chrono::milliseconds fallbackPollInterval = std::chrono::milliseconds(50)) {
        if (cancelled()) return false;
        std::unique_lock<std::mutex> guard(mutex_);
        for (;;) {
            if (!locked_) {
                locked_ = true;
                return true;
            }
            if (cancelled()) return false;
            cv_.wait_for(guard, fallbackPollInterval);
        }
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    bool locked_ = false;
};

// Execution-only acquisition for a caller-owned CancellableMutex. The caller
// supplies cancellation/currentness and remains responsible for request
// terminal, mailbox, lease, and shutdown ownership after an empty result.
template <typename Cancelled>
std::unique_lock<CancellableMutex> AcquireCancellableLock(
    CancellableMutex& mutex,
    Cancelled&& cancelled) {
    if (!mutex.AcquireRaw(cancelled)) {
        return {};
    }
    std::unique_lock<CancellableMutex> lock(mutex, std::adopt_lock);
    if (cancelled()) {
        lock.unlock();
        return {};
    }
    return lock;
}

// Legacy overload for raw std::mutex callers (e.g. standalone unit tests).
template <typename Cancelled>
std::unique_lock<std::mutex> AcquireCancellableLock(
    std::mutex& mutex,
    Cancelled&& cancelled) {
    std::unique_lock<std::mutex> lock(mutex, std::defer_lock);
    constexpr auto retryInterval = std::chrono::milliseconds(8);
    for (;;) {
        if (cancelled()) return {};
        if (lock.try_lock()) {
            if (!cancelled()) return lock;
            lock.unlock();
            return {};
        }
        if (cancelled()) return {};
        std::this_thread::sleep_for(retryInterval);
    }
}

namespace async_lifecycle_detail {

#ifdef _WIN32
inline std::uint64_t FileTimeValue(const FILETIME& value) noexcept {
    return (static_cast<std::uint64_t>(value.dwHighDateTime) << 32u) |
        static_cast<std::uint64_t>(value.dwLowDateTime);
}

struct ThreadCpuSample {
    std::uint64_t user100ns = 0u;
    std::uint64_t kernel100ns = 0u;
    bool available = false;
};

inline ThreadCpuSample CaptureCurrentThreadCpu() noexcept {
    FILETIME created{};
    FILETIME exited{};
    FILETIME kernel{};
    FILETIME user{};
    if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) return {};
    return ThreadCpuSample{FileTimeValue(user), FileTimeValue(kernel), true};
}

struct ThreadCycleSample {
    std::uint64_t cycles = 0u;
    bool available = false;
};

inline ThreadCycleSample CaptureCurrentThreadCycles() noexcept {
#if defined(_WIN32_WINNT) && _WIN32_WINNT >= 0x0600
    ULONG64 cycles = 0u;
    if (QueryThreadCycleTime(GetCurrentThread(), &cycles)) {
        return ThreadCycleSample{static_cast<std::uint64_t>(cycles), true};
    }
#endif
    return {};
}
#endif

inline void BeginObservation(ControlledAdmissionObservation& observation) noexcept {
#ifdef _WIN32
    const DWORD id = GetCurrentThreadId();
    observation.threadId.store(id, std::memory_order_relaxed);
    observation.threadIdAvailable.store(id != 0u, std::memory_order_relaxed);
    const ThreadCpuSample cpu = CaptureCurrentThreadCpu();
    if (cpu.available) {
        observation.userCpu100nsBefore.store(cpu.user100ns, std::memory_order_relaxed);
        observation.kernelCpu100nsBefore.store(cpu.kernel100ns, std::memory_order_relaxed);
    }
    observation.threadCpuAvailable.store(cpu.available, std::memory_order_relaxed);
    const ThreadCycleSample cycles = CaptureCurrentThreadCycles();
    if (cycles.available) observation.cyclesBefore.store(cycles.cycles, std::memory_order_relaxed);
    observation.cyclesAvailable.store(cycles.available, std::memory_order_relaxed);
#endif
    observation.entered.store(true, std::memory_order_release);
}

inline void FinishObservation(
    ControlledAdmissionObservation& observation,
    std::chrono::steady_clock::time_point started,
    std::chrono::steady_clock::time_point finished) noexcept {
    if constexpr (std::chrono::steady_clock::is_steady) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(finished - started);
        observation.waitNanoseconds.store(elapsed.count(), std::memory_order_relaxed);
        observation.waitAvailable.store(true, std::memory_order_relaxed);
    }
#ifdef _WIN32
    const ThreadCpuSample cpu = CaptureCurrentThreadCpu();
    if (cpu.available) {
        observation.userCpu100nsAfter.store(cpu.user100ns, std::memory_order_relaxed);
        observation.kernelCpu100nsAfter.store(cpu.kernel100ns, std::memory_order_relaxed);
    }
    observation.threadCpuAvailable.store(
        observation.threadCpuAvailable.load(std::memory_order_relaxed) && cpu.available,
        std::memory_order_relaxed);
    const ThreadCycleSample cycles = CaptureCurrentThreadCycles();
    if (cycles.available) {
        observation.cyclesAfter.store(cycles.cycles, std::memory_order_relaxed);
    }
    observation.cyclesAvailable.store(
        observation.cyclesAvailable.load(std::memory_order_relaxed) && cycles.available,
        std::memory_order_relaxed);
#endif
    observation.finished.store(true, std::memory_order_release);
}

}  // namespace async_lifecycle_detail

template <typename MutexType, typename Cancelled>
std::unique_lock<MutexType> AcquireCancellableLockObserved(
    MutexType& mutex,
    Cancelled&& cancelled,
    std::shared_ptr<ControlledAdmissionObservation> observation) {
    if (!observation) {
        return AcquireCancellableLock(mutex, std::forward<Cancelled>(cancelled));
    }

    async_lifecycle_detail::BeginObservation(*observation);
    const auto started = std::chrono::steady_clock::now();
    const auto countedCancellation = [&]() {
        observation->checks.fetch_add(1u, std::memory_order_relaxed);
        return cancelled();
    };
    try {
        auto lock = AcquireCancellableLock(mutex, countedCancellation);
        const auto finished = std::chrono::steady_clock::now();
        observation->acquired.store(lock.owns_lock(), std::memory_order_relaxed);
        async_lifecycle_detail::FinishObservation(*observation, started, finished);
        return lock;
    } catch (...) {
        const auto finished = std::chrono::steady_clock::now();
        async_lifecycle_detail::FinishObservation(*observation, started, finished);
        throw;
    }
}

// Common shutdown propagation for every async authority owner. Each owner only
// needs the standard SetClosing/SetWindowAlive pair; arrays are supported so a
// feature cannot silently forget one lane during ViewerApp teardown.
template <typename T>
void CloseAsyncOwner(T& owner) {
    owner.SetClosing(true);
    owner.SetWindowAlive(false);
}

template <typename T, std::size_t N>
void CloseAsyncOwner(std::array<T, N>& owners) {
    for (auto& owner : owners) CloseAsyncOwner(owner);
}

template <typename... Owners>
void CloseAsyncOwners(Owners&... owners) {
    (CloseAsyncOwner(owners), ...);
}

}  // namespace fasticc
