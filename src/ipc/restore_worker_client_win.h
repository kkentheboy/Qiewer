#pragma once

#include "../restore_engine.h"
#include "restore_worker_protocol.h"
#include "shared_surface_win.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

namespace fasticc::ipc::restoreworker {

enum class TransportOutcome : std::uint8_t {
    Completed = 0,
    Disabled,
    WorkerExecutableMissing,
    TransportFailed,
    Cancelled,
};

// Instance-owned out-of-process Restore transport client. Owned by
// RestoreExecutionService (never a global singleton) so each service instance
// controls its own isolated worker process and job-object lifetime.
class RestoreWorkerClient final {
public:
    RestoreWorkerClient() = default;
    ~RestoreWorkerClient() { Shutdown(); }

    RestoreWorkerClient(const RestoreWorkerClient&) = delete;
    RestoreWorkerClient& operator=(const RestoreWorkerClient&) = delete;

    static bool EnabledByEnvironment() noexcept;
    static bool WorkerExecutableAvailable() noexcept;

    TransportOutcome ProcessBgr8(
        std::uint32_t width,
        std::uint32_t height,
        std::uint32_t inputStrideBytes,
        const std::uint8_t* inputBgr8,
        std::uint32_t outputStrideBytes,
        std::uint8_t* outputBgr8,
        RestoreSdkRunStatus& outStatus,
        RestoreSdkDiagnostics& outDiagnostics,
        const std::function<bool()>& shouldCancel = {});

    void Trim() noexcept;
    void Shutdown() noexcept;

    std::uint32_t WorkerProcessIdForTest() const noexcept;
    std::uint64_t ResourceTransferAttemptsForTest() const noexcept;
    void TerminateWorkerForTest() noexcept;

private:
#ifdef _WIN32
    static std::wstring WorkerExecutablePath();
    bool WorkerAliveLocked() const noexcept;
    bool EnsureWorkerLocked(
        std::string& error,
        const std::function<bool()>& shouldCancel);
    bool LaunchWorkerLocked(
        std::string& error,
        const std::function<bool()>& shouldCancel);
    void ResetWorkerLocked() noexcept;
    RequestId NextRequestIdLocked() noexcept;
    bool WriteExactLocked(
        const void* data,
        DWORD bytes,
        DWORD timeoutMs,
        const std::function<bool()>& shouldCancel,
        TransportOutcome& outOutcome,
        std::string& error) noexcept;
    bool ReadExactLocked(
        void* data,
        DWORD bytes,
        DWORD timeoutMs,
        const std::function<bool()>& shouldCancel,
        TransportOutcome& outOutcome,
        std::string& error) noexcept;
    bool ReadHeaderLocked(
        RequestId requestId,
        DWORD timeoutMs,
        const std::function<bool()>& shouldCancel,
        MessageHeader& header,
        TransportOutcome& outOutcome,
        std::string& error);
    void ReleaseWorkerBufferLocked(const ResourceLease& lease) noexcept;

    mutable std::mutex ioMutex_;
    UniqueWinHandle pipe_{};
    UniqueWinHandle process_{};
    UniqueWinHandle job_{};
    DWORD processId_ = 0u;
    RequestId requestId_ = 0u;
    std::uint64_t resourceTransferAttempts_ = 0u;
#endif
};

}  // namespace fasticc::ipc::restoreworker
