#include "async_lifecycle.h"
#include "ipc/isolated_process_launch.h"
#include "ipc/process_contract.h"
#include "ipc/shared_surface_win.h"
#include "resource_budget.h"
#include "ui_async_gate.h"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <vector>
#endif

namespace {

struct FakeOwner {
    bool closing = false;
    bool windowAlive = true;
    int closingCalls = 0;
    int aliveCalls = 0;

    void SetClosing(bool value) {
        closing = value;
        ++closingCalls;
    }
    void SetWindowAlive(bool value) {
        windowAlive = value;
        ++aliveCalls;
    }
};

void Check(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void TestExistingAsyncLifecycle() {
    FakeOwner one;
    std::array<FakeOwner, 2> lanes{};
    fasticc::UiAsyncGate realGate;
    const auto ticket = realGate.Begin(L"source");

    fasticc::CloseAsyncOwners(one, lanes, realGate);

    Check(one.closing && !one.windowAlive, "single owner must close");
    Check(one.closingCalls == 1 && one.aliveCalls == 1, "single owner called exactly once");
    for (const auto& lane : lanes) {
        Check(lane.closing && !lane.windowAlive, "array lane must close");
        Check(lane.closingCalls == 1 && lane.aliveCalls == 1, "array lane called exactly once");
    }
    Check(!realGate.CanCommit(ticket), "real async gate ticket must be invalid after shutdown");
}

void TestCancellableLockPreCancelled() {
    std::mutex mutex;
    auto observation = std::make_shared<fasticc::ControlledAdmissionObservation>(
        fasticc::HeavyAdmissionLane::RecipePreview);
    auto lease = fasticc::AcquireCancellableLockObserved(mutex, [observation]() {
        return true;
    }, observation);

    Check(!lease.owns_lock(), "pre-cancelled acquisition must not retain the mutex");
    Check(observation->checks.load(std::memory_order_relaxed) == 1u,
        "pre-cancelled acquisition must check cancellation before trying the mutex");
    Check(observation->entered.load(std::memory_order_acquire) &&
        observation->finished.load(std::memory_order_acquire) &&
        !observation->acquired.load(std::memory_order_relaxed),
        "pre-cancelled observation must record entry, completion, and no grant");
    Check(observation->waitAvailable.load(std::memory_order_relaxed) &&
        observation->waitNanoseconds.load(std::memory_order_relaxed) >= 0,
        "pre-cancelled observation must report an available nonnegative wait duration");
    Check(mutex.try_lock(), "pre-cancelled acquisition must leave the mutex available");
    mutex.unlock();
}

void TestObservedMetricAvailability() {
    std::mutex mutex;
    auto observation = std::make_shared<fasticc::ControlledAdmissionObservation>(
        fasticc::HeavyAdmissionLane::RecipeSave);
    auto lease = fasticc::AcquireCancellableLockObserved(mutex, []() {
        return false;
    }, observation);
    Check(lease.owns_lock(), "available observation must not prevent a successful lock grant");
    Check(observation->acquired.load(std::memory_order_relaxed) &&
        observation->finished.load(std::memory_order_acquire),
        "successful observed acquisition must record grant and completion");
#ifdef _WIN32
    Check(observation->threadIdAvailable.load(std::memory_order_relaxed) &&
        observation->threadId.load(std::memory_order_relaxed) != 0u,
        "Windows observation must capture the current thread id");
    if (observation->threadCpuAvailable.load(std::memory_order_relaxed)) {
        Check(observation->userCpu100nsAfter.load(std::memory_order_relaxed) >=
                observation->userCpu100nsBefore.load(std::memory_order_relaxed) &&
            observation->kernelCpu100nsAfter.load(std::memory_order_relaxed) >=
                observation->kernelCpu100nsBefore.load(std::memory_order_relaxed),
            "Windows thread CPU endpoints must be monotonic when available");
    }
    if (observation->cyclesAvailable.load(std::memory_order_relaxed)) {
        Check(observation->cyclesAfter.load(std::memory_order_relaxed) >=
                observation->cyclesBefore.load(std::memory_order_relaxed),
            "Windows thread cycle endpoints must be monotonic when available");
    }
    Check(!observation->contextSwitchesAvailable.load(std::memory_order_relaxed),
        "context-switch count stays unavailable without a verified public SDK field");
#else
    Check(!observation->threadIdAvailable.load(std::memory_order_relaxed) &&
        !observation->threadCpuAvailable.load(std::memory_order_relaxed) &&
        !observation->cyclesAvailable.load(std::memory_order_relaxed) &&
        !observation->contextSwitchesAvailable.load(std::memory_order_relaxed),
        "non-Windows observation must explicitly mark Windows metrics unavailable");
#endif
}

void TestObservedLockNullProbeDelegates() {
    std::mutex mutex;
    unsigned checks = 0u;
    const std::shared_ptr<fasticc::ControlledAdmissionObservation> noObservation;
    auto lease = fasticc::AcquireCancellableLockObserved(mutex, [&checks]() {
        return ++checks == 2u;
    }, noObservation);
    Check(!lease.owns_lock() && checks == 2u,
        "null observation must delegate to the original lock helper semantics");
    Check(mutex.try_lock(), "null observation must preserve grant-race RAII release");
    mutex.unlock();
}

void TestCancellableLockWaitCancellationAndMeasurement() {
    std::mutex mutex;
    std::unique_lock<std::mutex> holder(mutex);
    auto observation = std::make_shared<fasticc::ControlledAdmissionObservation>(
        fasticc::HeavyAdmissionLane::CompareDetail);
    std::atomic<unsigned> predicateCalls{0u};
    std::unique_lock<std::mutex> lease;

    std::thread waiter([&]() {
        lease = fasticc::AcquireCancellableLockObserved(mutex, [&predicateCalls]() {
            return predicateCalls.fetch_add(1u, std::memory_order_relaxed) + 1u >= 4u;
        }, observation);
    });
    waiter.join();

    const auto checks = observation->checks.load(std::memory_order_relaxed);
    const auto elapsed = std::chrono::nanoseconds(
        observation->waitNanoseconds.load(std::memory_order_relaxed));
    Check(!lease.owns_lock(), "cancelled waiter must not retain the mutex");
    Check(checks == 4u, "wait cancellation must be observed through bounded predicate polling");
    Check(observation->finished.load(std::memory_order_acquire) &&
        !observation->acquired.load(std::memory_order_relaxed),
        "cancelled wait observation must finish without reporting a grant");
    Check(observation->waitAvailable.load(std::memory_order_relaxed) &&
        elapsed >= std::chrono::milliseconds(8),
        "observed contended wait must retain the existing 8 ms retry interval");
    std::cout << "AcquireCancellableLock wait sample: elapsed_ms="
              << std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count()
              << " cancellation_checks=" << checks
              << " thread_cpu_available="
              << (observation->threadCpuAvailable.load(std::memory_order_relaxed) ? 1 : 0)
              << " cycles_available="
              << (observation->cyclesAvailable.load(std::memory_order_relaxed) ? 1 : 0)
              << " context_switches_available="
              << (observation->contextSwitchesAvailable.load(std::memory_order_relaxed) ? 1 : 0)
              << '\n';
}

void TestCancellableLockCancellationAtGrant() {
    std::mutex mutex;
    auto observation = std::make_shared<fasticc::ControlledAdmissionObservation>(
        fasticc::HeavyAdmissionLane::Compression);
    unsigned predicateCalls = 0u;
    auto lease = fasticc::AcquireCancellableLockObserved(mutex, [&predicateCalls]() {
        return ++predicateCalls == 2u;
    }, observation);

    Check(!lease.owns_lock(), "cancellation immediately after grant must release the mutex");
    Check(observation->checks.load(std::memory_order_relaxed) == 2u,
        "grant-boundary cancellation must be checked after locking");
    Check(observation->finished.load(std::memory_order_acquire) &&
        !observation->acquired.load(std::memory_order_relaxed),
        "grant-boundary cancellation must report no retained grant");
    Check(mutex.try_lock(), "grant-boundary cancellation must make the mutex available again");
    mutex.unlock();
}

void TestCancellableLockCompetitionAndShutdown() {
    {
        std::mutex mutex;
        std::unique_lock<std::mutex> holder(mutex);
        std::mutex signalMutex;
        std::condition_variable signal;
        bool observedFailedTry = false;
        std::atomic<bool> waiterAcquired{false};
        std::atomic<unsigned> predicateCalls{0u};
        auto observation = std::make_shared<fasticc::ControlledAdmissionObservation>(
            fasticc::HeavyAdmissionLane::Compression);

        std::thread waiter([&]() {
            auto lease = fasticc::AcquireCancellableLockObserved(mutex, [&]() {
                const unsigned count = predicateCalls.fetch_add(1u, std::memory_order_relaxed) + 1u;
                if (count >= 2u) {
                    {
                        std::lock_guard<std::mutex> lock(signalMutex);
                        observedFailedTry = true;
                    }
                    signal.notify_one();
                }
                return false;
            }, observation);
            waiterAcquired.store(lease.owns_lock(), std::memory_order_release);
        });
        {
            std::unique_lock<std::mutex> lock(signalMutex);
            signal.wait(lock, [&]() { return observedFailedTry; });
        }
        holder.unlock();
        waiter.join();
        Check(waiterAcquired.load(std::memory_order_acquire),
            "waiting contender must acquire after the owner releases");
        Check(observation->acquired.load(std::memory_order_relaxed) &&
            observation->finished.load(std::memory_order_acquire),
            "successful contender observation must report an acquired, finished request");
        Check(mutex.try_lock(), "successful RAII lease must release when its worker scope ends");
        mutex.unlock();
    }

    {
        std::mutex mutex;
        std::unique_lock<std::mutex> holder(mutex);
        std::mutex signalMutex;
        std::condition_variable signal;
        bool observedFailedTry = false;
        std::atomic<bool> closing{false};
        std::atomic<unsigned> predicateCalls{0u};
        std::unique_lock<std::mutex> waiterLease;
        auto observation = std::make_shared<fasticc::ControlledAdmissionObservation>(
            fasticc::HeavyAdmissionLane::WebpPrepare);

        std::thread waiter([&]() {
            waiterLease = fasticc::AcquireCancellableLockObserved(mutex, [&]() {
                const unsigned count = predicateCalls.fetch_add(1u, std::memory_order_relaxed) + 1u;
                if (count >= 2u) {
                    {
                        std::lock_guard<std::mutex> lock(signalMutex);
                        observedFailedTry = true;
                    }
                    signal.notify_one();
                }
                return closing.load(std::memory_order_acquire);
            }, observation);
        });
        {
            std::unique_lock<std::mutex> lock(signalMutex);
            signal.wait(lock, [&]() { return observedFailedTry; });
        }
        closing.store(true, std::memory_order_release);
        waiter.join();
        Check(!waiterLease.owns_lock(), "shutdown cancellation must let a waiting acquisition leave");
        Check(observation->finished.load(std::memory_order_acquire) &&
            !observation->acquired.load(std::memory_order_relaxed),
            "shutdown observation must finish without reporting a grant");
        Check(holder.owns_lock(), "cancelled waiter must not take the shutdown owner's mutex");
    }
}

void TestCancellableLockExceptionRelease() {
    std::mutex mutex;
    bool threw = false;
    unsigned predicateCalls = 0u;
    auto observation = std::make_shared<fasticc::ControlledAdmissionObservation>(
        fasticc::HeavyAdmissionLane::OcrRegional);
    try {
        auto lease = fasticc::AcquireCancellableLockObserved(mutex, [&predicateCalls]() {
            if (++predicateCalls == 2u) {
                throw std::runtime_error("simulated cancellation predicate failure");
            }
            return false;
        }, observation);
        Check(lease.owns_lock(), "exception proof must acquire before throwing");
    } catch (const std::runtime_error&) {
        threw = true;
    }

    Check(threw, "exception proof must propagate the predicate exception");
    Check(observation->checks.load(std::memory_order_relaxed) == 2u &&
        observation->finished.load(std::memory_order_acquire) &&
        !observation->acquired.load(std::memory_order_relaxed),
        "exception must finish diagnostics without reporting a returned lock");
    Check(mutex.try_lock(), "exception after acquisition must release the RAII mutex lease");
    mutex.unlock();
}

void TestCancellableMutexCondVarWakeup() {
    // 1. Unlock wakes contended waiter immediately without polling.
    {
        fasticc::CancellableMutex mutex;
        std::unique_lock<fasticc::CancellableMutex> holder(mutex);
        std::atomic<bool> entered{false};
        std::atomic<bool> acquired{false};
        auto obs = std::make_shared<fasticc::ControlledAdmissionObservation>(
            fasticc::HeavyAdmissionLane::RecipePreview);
        std::thread waiter([&]() {
            auto lease = fasticc::AcquireCancellableLockObserved(mutex, [&]() {
                entered.store(true, std::memory_order_release);
                return false;
            }, obs);
            acquired.store(lease.owns_lock(), std::memory_order_release);
        });
        while (!entered.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        const auto t0 = std::chrono::steady_clock::now();
        holder.unlock();
        waiter.join();
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();
        Check(acquired.load(std::memory_order_acquire),
            "CancellableMutex waiter must acquire upon unlock");
        Check(elapsedMs < 40,
            "CancellableMutex unlock wakeup must not sleep for fallback interval");
        Check(mutex.try_lock(), "CancellableMutex RAII lease must release on scope exit");
        mutex.unlock();
    }

    // 2. NotifyCancel wakes contended waiter immediately without waiting for unlock.
    {
        fasticc::CancellableMutex mutex;
        std::unique_lock<fasticc::CancellableMutex> holder(mutex);
        std::atomic<bool> cancelFlag{false};
        std::atomic<bool> entered{false};
        std::atomic<bool> acquired{true};
        std::thread waiter([&]() {
            auto lease = fasticc::AcquireCancellableLock(mutex, [&]() {
                entered.store(true, std::memory_order_release);
                return cancelFlag.load(std::memory_order_acquire);
            });
            acquired.store(lease.owns_lock(), std::memory_order_release);
        });
        while (!entered.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        const auto t0 = std::chrono::steady_clock::now();
        cancelFlag.store(true, std::memory_order_release);
        mutex.NotifyCancel();
        waiter.join();
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();
        Check(!acquired.load(std::memory_order_acquire),
            "CancellableMutex cancelled waiter must not acquire");
        Check(elapsedMs < 40,
            "CancellableMutex NotifyCancel must wake waiter promptly");
        Check(holder.owns_lock(), "holder must retain CancellableMutex after waiter cancels");
    }

    // 3. Grant-boundary cancellation and predicate exception both release the mutex.
    {
        fasticc::CancellableMutex mutex;
        unsigned calls = 0u;
        auto lease = fasticc::AcquireCancellableLock(mutex, [&]() {
            return ++calls == 2u;
        });
        Check(!lease.owns_lock() && calls == 2u,
            "CancellableMutex grant-boundary cancel must release");
        Check(mutex.try_lock(), "CancellableMutex must be unlocked after grant-boundary cancel");
        mutex.unlock();

        bool threw = false;
        calls = 0u;
        try {
            auto exLease = fasticc::AcquireCancellableLock(mutex, [&]() -> bool {
                if (++calls == 2u) throw std::runtime_error("boom");
                return false;
            });
            (void)exLease;
        } catch (const std::runtime_error&) {
            threw = true;
        }
        Check(threw, "CancellableMutex must propagate predicate exception");
        Check(mutex.try_lock(), "CancellableMutex must release on predicate exception");
        mutex.unlock();
    }
}

void TestIpcWireContract() {
    using namespace fasticc::ipc;

    MessageHeader header{};
    header.type = MessageType::Hello;
    header.requestId = 17u;
    header.generation = fasticc::GenerationTag(12u);
    Check(ValidateHeader(header) == ErrorCode::None, "valid IPC header rejected");

    MessageHeader badVersion = header;
    badVersion.version.major = static_cast<std::uint16_t>(kProtocolMajor + 1u);
    Check(ValidateHeader(badVersion) == ErrorCode::UnsupportedVersion, "protocol mismatch must fail");

    MessageHeader oversized = header;
    oversized.payloadSize = kMaxControlPayloadBytes + 1u;
    Check(ValidateHeader(oversized) == ErrorCode::OversizedControlPayload, "oversized control payload must fail");

    MessageHeader badType = header;
    badType.type = static_cast<MessageType>(0xffffu);
    Check(ValidateHeader(badType) == ErrorCode::InvalidMessageType, "unknown message type must fail");

    Check(ValidateArrayCount(4u, 8u, 32u) == ErrorCode::None, "valid IPC array count rejected");
    Check(
        ValidateArrayCount(0xffffffffu, 0xffffffffu, 0u) == ErrorCode::InvalidCount,
        "overflowing IPC count must fail");
    Check(ValidateArrayCount(2u, 8u, 15u) == ErrorCode::InvalidCount, "count/payload mismatch must fail");

    const std::uint32_t magic = kProtocolMagic;
    std::uint8_t magicBytes[sizeof(magic)]{};
    std::memcpy(magicBytes, &magic, sizeof(magic));
    Check(
        magicBytes[0] == static_cast<std::uint8_t>('Q') &&
            magicBytes[1] == static_cast<std::uint8_t>('I') &&
            magicBytes[2] == static_cast<std::uint8_t>('P') &&
            magicBytes[3] == static_cast<std::uint8_t>('C'),
        "IPC wire contract requires Windows little-endian QIPC magic");

    SurfaceDescriptor surface{};
    surface.width = 1024u;
    surface.height = 512u;
    surface.rowStrideBytes = 4096u;
    surface.byteSize = static_cast<std::uint64_t>(surface.rowStrideBytes) * surface.height;
    surface.pixelFormat = WirePixelFormat::Bgra8Unorm;
    surface.transport = SurfaceTransport::CpuSharedMemory;
    surface.handleType = HandleType::Win32FileMapping;
    Check(ValidateSurfaceDescriptor(surface) == ErrorCode::None, "valid CPU shared surface rejected");

    SurfaceDescriptor badStride = surface;
    badStride.rowStrideBytes = 1024u;
    Check(ValidateSurfaceDescriptor(badStride) == ErrorCode::InvalidSurfaceStride, "undersized row stride must fail");

    SurfaceDescriptor badBytes = surface;
    badBytes.byteSize = surface.byteSize - 1u;
    Check(
        ValidateSurfaceDescriptor(badBytes) == ErrorCode::SurfaceByteRangeOverflow,
        "undersized surface byte range must fail");

    SurfaceDescriptor badHandle = surface;
    badHandle.handleType = HandleType::DxgiNtHandle;
    Check(ValidateSurfaceDescriptor(badHandle) == ErrorCode::InvalidHandleType, "transport/handle mismatch must fail");

    SurfaceDescriptor badFormat = surface;
    badFormat.pixelFormat = static_cast<WirePixelFormat>(0xffu);
    Check(ValidateSurfaceDescriptor(badFormat) == ErrorCode::InvalidPixelFormat, "unknown pixel format must fail");

    RectI32 rect{4, 8, 100u, 120u};
    Check(ValidateRect(rect, surface) == ErrorCode::None, "valid shared-surface rect rejected");
    RectI32 outOfRange{1000, 0, 100u, 8u};
    Check(ValidateRect(outOfRange, surface) == ErrorCode::InvalidRect, "out-of-range rect must fail");
    RectI32 negative{-1, 0, 1u, 1u};
    Check(ValidateRect(negative, surface) == ErrorCode::InvalidRect, "negative rect must fail");

    ResourceLease lease{};
    lease.resourceId = 1u;
    lease.leaseId = 2u;
    lease.byteSize = surface.byteSize;
    lease.handleValue = 3u;
    lease.handleType = HandleType::Win32FileMapping;
    Check(ValidateLease(lease) == ErrorCode::None, "valid resource lease rejected");
    lease.resourceId = 0u;
    Check(ValidateLease(lease) == ErrorCode::InvalidLease, "zero resource id must fail");

    Check(
        CanCommit(fasticc::GenerationTag(9u), fasticc::GenerationTag(9u)),
        "current generation must be eligible to commit");
    Check(
        !CanCommit(fasticc::GenerationTag(8u), fasticc::GenerationTag(9u)),
        "stale generation must never commit");
    Check(
        !CanCommit(fasticc::GenerationTag(), fasticc::GenerationTag()),
        "zero generation must never become commit authority");

    SurfaceDescriptor largeSurface{};
    largeSurface.width = 32768u;
    largeSurface.height = 32768u;
    largeSurface.rowStrideBytes = 32768u * 4u;
    largeSurface.byteSize =
        static_cast<std::uint64_t>(largeSurface.rowStrideBytes) * largeSurface.height;
    largeSurface.pixelFormat = WirePixelFormat::Bgra8Unorm;
    largeSurface.transport = SurfaceTransport::CpuSharedMemory;
    largeSurface.handleType = HandleType::Win32FileMapping;
    Check(largeSurface.byteSize > kMaxControlPayloadBytes, "large-surface proof is not actually large");
    Check(ValidateSurfaceDescriptor(largeSurface) == ErrorCode::None, "large shared-surface descriptor rejected");
    Check(header.payloadSize == 0u, "large pixels must not enter ordinary IPC payload");
}

void TestResourceBudgetRegistrationProof() {
    std::size_t sharedSurfaceBytes = 4096u;
    fasticc::ResourceBudgetCoordinator coordinator;
    fasticc::ResourceBudgetOwnerRegistration registration{};
    registration.name = "PR11 IPC shared-surface proof";
    registration.softQuotaBytes = sharedSurfaceBytes * 2u;
    registration.usageBytes = [&sharedSurfaceBytes]() { return sharedSurfaceBytes; };
    registration.reclaim = [](const fasticc::ResourcePressure&) {};
    const auto ownerId = coordinator.RegisterOwner(std::move(registration));
    Check(coordinator.UnregisterOwner(ownerId), "shared-surface proof owner must unregister cleanly");
}

#ifdef _WIN32

constexpr std::uint32_t kProbeMagic = 0x31525051u;
constexpr DWORD kWorkerCrashExitCode = 197u;
constexpr DWORD kHostCrashExitCode = 198u;
constexpr std::uint64_t kProbeSurfaceBytes = 8u * 8u * 4u;

struct SharedProbePayload final {
    std::uint32_t magic = kProbeMagic;
    std::uint32_t ack = 0u;
    std::uint64_t generation = 41u;
    std::uint64_t checksum = 0x1122334455667788ull;
};

struct ChildProcess final {
    fasticc::ipc::UniqueWinHandle process{};
    fasticc::ipc::UniqueWinHandle thread{};
};

std::wstring ModulePath() {
    std::wstring path(32768u, L'\0');
    const DWORD copied = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    Check(copied != 0u && copied < path.size(), "GetModuleFileNameW failed");
    path.resize(copied);
    return path;
}

std::wstring AsWide(const std::string& value) {
    return std::wstring(value.begin(), value.end());
}

ChildProcess SpawnSelfWithInheritedHandle(
    const std::string& mode,
    HANDLE inheritedHandle,
    const std::string& extraArgument = {}) {
    SIZE_T attributeBytes = 0u;
    InitializeProcThreadAttributeList(nullptr, 1u, 0u, &attributeBytes);
    Check(attributeBytes != 0u, "attribute-list sizing failed");

    std::vector<std::uint8_t> attributes(attributeBytes);
    auto* attributeList =
        reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
    Check(
        InitializeProcThreadAttributeList(attributeList, 1u, 0u, &attributeBytes) != FALSE,
        "attribute-list initialization failed");

    HANDLE handleList[1]{inheritedHandle};
    const BOOL updated = UpdateProcThreadAttribute(
        attributeList,
        0u,
        PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        handleList,
        sizeof(handleList),
        nullptr,
        nullptr);
    Check(updated != FALSE, "explicit inherited-handle list failed");

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = attributeList;

    const std::wstring executable = ModulePath();
    std::wstring commandLine =
        L"\"" + executable + L"\" " + AsWide(mode) + L" " +
        std::to_wstring(reinterpret_cast<std::uintptr_t>(inheritedHandle));
    if (!extraArgument.empty()) {
        commandLine += L" ";
        commandLine += AsWide(extraArgument);
    }
    std::vector<wchar_t> writableCommand(commandLine.begin(), commandLine.end());
    writableCommand.push_back(L'\0');

    PROCESS_INFORMATION processInfo{};
    const BOOL created = CreateProcessW(
        executable.c_str(),
        writableCommand.data(),
        nullptr,
        nullptr,
        TRUE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &startup.StartupInfo,
        &processInfo);
    DeleteProcThreadAttributeList(attributeList);
    Check(created != FALSE, "cross-process IPC proof worker failed to start");

    ChildProcess child{};
    child.process.Reset(processInfo.hProcess);
    child.thread.Reset(processInfo.hThread);
    return child;
}

DWORD WaitChild(ChildProcess& child) {
    Check(WaitForSingleObject(child.process.Get(), 10000u) == WAIT_OBJECT_0, "IPC proof child timed out");
    DWORD exitCode = STILL_ACTIVE;
    Check(GetExitCodeProcess(child.process.Get(), &exitCode) != FALSE, "GetExitCodeProcess failed");
    return exitCode;
}

DWORD CurrentProcessHandleCount() {
    DWORD count = 0u;
    Check(GetProcessHandleCount(GetCurrentProcess(), &count) != FALSE, "GetProcessHandleCount failed");
    return count;
}

HANDLE ParseHandleArgument(const char* text) {
    if (text == nullptr || *text == '\0') {
        return nullptr;
    }
    char* end = nullptr;
    const unsigned long long value = std::strtoull(text, &end, 10);
    if (end == text || *end != '\0') {
        return nullptr;
    }
    return reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(value));
}

int RunCpuWorker(int argc, char** argv, bool crash) {
    if (argc < 3) {
        return 20;
    }
    HANDLE mapping = ParseHandleArgument(argv[2]);
    auto surface = fasticc::ipc::CpuSharedSurface::OpenInherited(mapping, sizeof(SharedProbePayload));
    if (!surface.IsValid()) {
        return 21;
    }
    auto* payload = static_cast<SharedProbePayload*>(surface.Data());
    if (payload->magic != kProbeMagic ||
        payload->generation != 41u ||
        payload->checksum != 0x1122334455667788ull) {
        return 22;
    }
    if (crash) {
        TerminateProcess(GetCurrentProcess(), kWorkerCrashExitCode);
        return 23;
    }
    payload->ack = 0xa5a55a5au;
    return 0;
}

int RunHostCrashWorker(int argc, char** argv) {
    if (argc < 4) {
        return 30;
    }
    HANDLE readyEvent = ParseHandleArgument(argv[2]);
    if (readyEvent == nullptr) {
        return 31;
    }
    const std::wstring mappingName = AsWide(argv[3]);
    HANDLE mapping = CreateFileMappingW(
        INVALID_HANDLE_VALUE,
        nullptr,
        PAGE_READWRITE,
        0u,
        4096u,
        mappingName.c_str());
    if (mapping == nullptr) {
        return 32;
    }
    if (SetEvent(readyEvent) == FALSE) {
        return 33;
    }
    TerminateProcess(GetCurrentProcess(), kHostCrashExitCode);
    return 34;
}

void RunCpuSharedSurfaceRound(std::uint64_t leaseId) {
    auto surface = fasticc::ipc::CpuSharedSurface::Create(kProbeSurfaceBytes, true);
    Check(surface.IsValid(), "CPU shared surface creation failed");
    auto* payload = static_cast<SharedProbePayload*>(surface.Data());
    *payload = SharedProbePayload{};

    const auto descriptor = surface.Descriptor(
        8u,
        8u,
        32u,
        fasticc::ipc::WirePixelFormat::Bgra8Unorm);
    Check(
        fasticc::ipc::ValidateSurfaceDescriptor(descriptor) == fasticc::ipc::ErrorCode::None,
        "CPU shared surface descriptor failed validation");
    Check(
        fasticc::ipc::ValidateLease(surface.Lease(1u, leaseId)) == fasticc::ipc::ErrorCode::None,
        "CPU shared surface lease failed validation");

    auto child = SpawnSelfWithInheritedHandle("--ipc-cpu-worker", surface.MappingHandle());
    Check(WaitChild(child) == 0u, "CPU shared-surface worker failed");
    Check(payload->ack == 0xa5a55a5au, "CPU shared-surface worker did not write through mapping");
}

void RunCpuCrashRound() {
    auto surface = fasticc::ipc::CpuSharedSurface::Create(sizeof(SharedProbePayload), true);
    Check(surface.IsValid(), "worker-crash surface creation failed");
    *static_cast<SharedProbePayload*>(surface.Data()) = SharedProbePayload{};
    auto child = SpawnSelfWithInheritedHandle("--ipc-cpu-worker-crash", surface.MappingHandle());
    Check(WaitChild(child) == kWorkerCrashExitCode, "worker crash cleanup proof exit code mismatch");
}

void TestOpenInheritedOwnership() {
    using fasticc::ipc::CpuSharedSurface;
    using fasticc::ipc::UniqueWinHandle;
    const DWORD handlesBefore = CurrentProcessHandleCount();
    {
        auto original = CpuSharedSurface::Create(4096u, false);
        Check(original.IsValid(), "ownership source mapping creation failed");
        HANDLE duplicate = nullptr;
        Check(DuplicateHandle(GetCurrentProcess(), original.MappingHandle(),
            GetCurrentProcess(), &duplicate, 0, FALSE, DUPLICATE_SAME_ACCESS) != FALSE,
            "ownership mapping duplication failed");
        UniqueWinHandle caller(duplicate);
        {
            auto opened = CpuSharedSurface::OpenInherited(caller.Get(), 4096u);
            Check(opened.IsValid(), "successful inherited mapping must open");
            Check(opened.MappingHandle() == caller.Get(), "success must adopt the supplied handle");
            caller.Release(); // Production PdfWorkerClient transfers only after success.
            *static_cast<unsigned char*>(opened.Data()) = 0x5a;
            Check(*static_cast<const unsigned char*>(original.Data()) == 0x5a,
                "adopted mapping must retain shared contents");
            auto moved = std::move(opened);
            Check(!opened.IsValid() && moved.IsValid(), "move must transfer sole mapping ownership");
            moved.Reset();
            moved.Reset();
            DWORD flags = 0;
            Check(!GetHandleInformation(duplicate, &flags) && GetLastError() == ERROR_INVALID_HANDLE,
                "adopted handle must close exactly at owner reset");
        }
        Check(original.IsValid(), "closing duplicate must retain original mapping");
        {
            UniqueWinHandle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            Check(static_cast<bool>(event), "failure ownership event creation failed");
            const DWORD withEvent = CurrentProcessHandleCount();
            auto invalid = CpuSharedSurface::OpenInherited(event.Get(), 4096u);
            Check(!invalid.IsValid(), "non-mapping handle must fail MapViewOfFile");
            DWORD flags = 0;
            Check(GetHandleInformation(event.Get(), &flags) != FALSE && SetEvent(event.Get()),
                "mapping failure must leave caller's handle usable");
            Check(CurrentProcessHandleCount() == withEvent, "failed mapping must not leak handles");
        }
        auto invalidSize = CpuSharedSurface::OpenInherited(original.MappingHandle(), 0u);
        Check(!invalidSize.IsValid(), "zero-sized inherited mapping must fail");
        DWORD flags = 0;
        Check(GetHandleInformation(original.MappingHandle(), &flags) != FALSE,
            "argument rejection must not consume caller's mapping");
    }
    Check(CurrentProcessHandleCount() == handlesBefore, "ownership success/failure paths leaked handles");
}

void TestCpuCrossProcessAndCrashCleanup() {
    const DWORD surfaceHandlesBefore = CurrentProcessHandleCount();
    {
        auto surface = fasticc::ipc::CpuSharedSurface::Create(kProbeSurfaceBytes, true);
        Check(surface.IsValid(), "CPU shared surface lifecycle proof creation failed");
    }
    Check(
        CurrentProcessHandleCount() == surfaceHandlesBefore,
        "CPU shared surface create/destroy leaked host handles");

    // CreateProcessW and the child-launch runtime can establish process-global Windows
    // infrastructure on first use. Warm both normal and crash paths before taking the
    // repeated-load baseline; all explicit mapping/process/thread handles are already RAII.
    RunCpuSharedSurfaceRound(1u);
    RunCpuCrashRound();

    const DWORD handlesBefore = CurrentProcessHandleCount();
    for (int iteration = 0; iteration < 16; ++iteration) {
        RunCpuSharedSurfaceRound(static_cast<std::uint64_t>(iteration + 2));
        Check(
            CurrentProcessHandleCount() == handlesBefore,
            "repeated cross-process shared-surface proof leaked host handles");
    }

    RunCpuCrashRound();
    Check(
        CurrentProcessHandleCount() == handlesBefore,
        "worker crash cleanup proof leaked host handles");
}

void TestHostCrashCleanup() {
    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    fasticc::ipc::UniqueWinHandle readyEvent(CreateEventW(&security, TRUE, FALSE, nullptr));
    Check(static_cast<bool>(readyEvent), "host-crash ready event creation failed");

    const std::string mappingName =
        "Local\\QiewerPr11HostCrash_" + std::to_string(GetCurrentProcessId());
    auto child = SpawnSelfWithInheritedHandle("--ipc-host-crash", readyEvent.Get(), mappingName);
    Check(WaitForSingleObject(readyEvent.Get(), 10000u) == WAIT_OBJECT_0, "host-crash worker never became ready");
    Check(WaitChild(child) == kHostCrashExitCode, "host-crash proof exit code mismatch");

    const std::wstring wideName = AsWide(mappingName);
    HANDLE staleMapping = OpenFileMappingW(FILE_MAP_READ, FALSE, wideName.c_str());
    if (staleMapping != nullptr) {
        CloseHandle(staleMapping);
    }
    Check(staleMapping == nullptr, "host crash left named shared-surface resource alive");
}

void TestDxgiSharedHandleProof() {
    Check(fasticc::ipc::RunDxgiSharedNtHandleProof(), "DXGI NT shared-handle proof failed");
}

int RunBoundedSleepChild() {
    Sleep(30000u);
    return 0;
}

int RunBoundedForkChild() {
    wchar_t modulePath[32768]{};
    const DWORD length = GetModuleFileNameW(
        nullptr, modulePath, static_cast<DWORD>(std::size(modulePath)));
    if (length == 0u || length >= std::size(modulePath)) return 10;
    std::wstring command = L"\"";
    command.append(modulePath, length);
    command += L"\" --bounded-child-sleep";
    std::vector<wchar_t> mutableCommand(command.begin(), command.end());
    mutableCommand.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (CreateProcessW(
            modulePath, mutableCommand.data(), nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
        TerminateProcess(process.hProcess, 1u);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return 1; // Unexpectedly allowed to spawn grandchild!
    }
    return GetLastError() == ERROR_NOT_ENOUGH_QUOTA ? 0 : 2;
}

void TestBoundedChildProcessLaunch() {
    wchar_t modulePath[32768]{};
    const DWORD length = GetModuleFileNameW(
        nullptr, modulePath, static_cast<DWORD>(std::size(modulePath)));
    Check(length > 0u && length < std::size(modulePath), "bounded launch self path query failed");
    const std::wstring selfPath(modulePath, length);

    // 1. KILL_ON_JOB_CLOSE must immediately terminate child when job handle closes.
    {
        fasticc::ipc::BoundedProcessLaunchOptions options{};
        options.applicationPath = selfPath.c_str();
        options.commandLine = L"\"" + selfPath + L"\" --bounded-child-sleep";
        options.priorityClass = BELOW_NORMAL_PRIORITY_CLASS;
        options.enableEcoQos = true;
        options.jobLimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        options.activeProcessLimit = 1u;
        options.processMemoryLimitBytes = 256ull * 1024ull * 1024ull;
        options.requireJobObject = true;

        fasticc::ipc::BoundedProcessHandles launched{};
        DWORD error = ERROR_SUCCESS;
        Check(
            fasticc::ipc::LaunchBoundedChildProcess(options, launched, &error),
            "LaunchBoundedChildProcess failed for sleep child");
        Check(launched.process != nullptr && launched.job != nullptr,
            "bounded launch must return valid process and job handles");
        Check(WaitForSingleObject(launched.process, 30u) == WAIT_TIMEOUT,
            "bounded sleep child exited prematurely");
        CloseHandle(launched.job);
        Check(WaitForSingleObject(launched.process, 2000u) == WAIT_OBJECT_0,
            "closing job handle must immediately terminate bounded child");
        CloseHandle(launched.thread);
        CloseHandle(launched.process);
    }

    // 2. ActiveProcessLimit=1 must prevent child from spawning a grandchild.
    {
        fasticc::ipc::BoundedProcessLaunchOptions options{};
        options.applicationPath = selfPath.c_str();
        options.commandLine = L"\"" + selfPath + L"\" --bounded-child-fork";
        options.priorityClass = BELOW_NORMAL_PRIORITY_CLASS;
        options.enableEcoQos = true;
        options.jobLimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        options.activeProcessLimit = 1u;
        options.processMemoryLimitBytes = 256ull * 1024ull * 1024ull;
        options.requireJobObject = true;

        fasticc::ipc::BoundedProcessHandles launched{};
        DWORD error = ERROR_SUCCESS;
        Check(
            fasticc::ipc::LaunchBoundedChildProcess(options, launched, &error),
            "LaunchBoundedChildProcess failed for fork child");
        Check(WaitForSingleObject(launched.process, 5000u) == WAIT_OBJECT_0,
            "bounded fork child did not exit in time");
        DWORD exitCode = 99u;
        Check(GetExitCodeProcess(launched.process, &exitCode) && exitCode == 0u,
            "ActiveProcessLimit=1 must reject grandchild spawn with ERROR_NOT_ENOUGH_QUOTA");
        CloseHandle(launched.job);
        CloseHandle(launched.thread);
        CloseHandle(launched.process);
    }
}

#endif  // _WIN32

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    if (argc >= 2 && std::strcmp(argv[1], "--ipc-cpu-worker") == 0) {
        return RunCpuWorker(argc, argv, false);
    }
    if (argc >= 2 && std::strcmp(argv[1], "--ipc-cpu-worker-crash") == 0) {
        return RunCpuWorker(argc, argv, true);
    }
    if (argc >= 2 && std::strcmp(argv[1], "--ipc-host-crash") == 0) {
        return RunHostCrashWorker(argc, argv);
    }
    if (argc >= 2 && std::strcmp(argv[1], "--bounded-child-sleep") == 0) {
        return RunBoundedSleepChild();
    }
    if (argc >= 2 && std::strcmp(argv[1], "--bounded-child-fork") == 0) {
        return RunBoundedForkChild();
    }
#else
    (void)argc;
    (void)argv;
#endif

    TestExistingAsyncLifecycle();
    TestCancellableLockPreCancelled();
    TestObservedMetricAvailability();
    TestObservedLockNullProbeDelegates();
    TestCancellableLockWaitCancellationAndMeasurement();
    TestCancellableLockCancellationAtGrant();
    TestCancellableLockCompetitionAndShutdown();
    TestCancellableLockExceptionRelease();
    TestCancellableMutexCondVarWakeup();
    TestIpcWireContract();
    TestResourceBudgetRegistrationProof();

#ifdef _WIN32
    TestOpenInheritedOwnership();
    TestCpuCrossProcessAndCrashCleanup();
    TestHostCrashCleanup();
    TestDxgiSharedHandleProof();
    TestBoundedChildProcessLaunch();
#endif

    std::cout << "PASS: async lifecycle + PR11 IPC/shared-surface proof\n";
    return 0;
}
