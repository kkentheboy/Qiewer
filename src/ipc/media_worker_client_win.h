#pragma once

#include "../file_identity.h"
#include "../raw_worker.h"
#include "media_worker_protocol.h"
#include "shared_surface_win.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace fasticc::ipc::mediaworker {

enum class CallStatus : std::uint8_t {
    Success = 0,
    Disabled,
    WorkerUnavailable,
    OperationFailed,
    TransportFailed,
    Cancelled,
    Timeout,
};

class MediaWorkerClient final {
public:
    static MediaWorkerClient& Shared() noexcept;
    MediaWorkerClient(const MediaWorkerClient&) = delete;
    MediaWorkerClient& operator=(const MediaWorkerClient&) = delete;

    static bool EnabledByEnvironment() noexcept;
    static bool WorkerExecutableAvailable() noexcept;

    CallStatus DecodeRawPreview(
        const std::wstring& sourcePath,
        int timeoutMs,
        bool allowShellFallback,
        UINT requestedEdge,
        bool backgroundLane,
        RawWorkerResult& outResult,
        const std::function<bool()>& shouldCancel = {});

    CallStatus DecodeRawFull(
        const std::wstring& sourcePath,
        int timeoutMs,
        RawWorkerResult& outResult,
        const std::function<bool()>& shouldCancel = {});

    CallStatus DecodeRawColorDraft(
        const std::wstring& sourcePath,
        int timeoutMs,
        RawWorkerResult& outResult,
        const std::function<bool()>& shouldCancel = {});

    CallStatus ReadRawShootingMetadata(
        const std::wstring& sourcePath,
        int timeoutMs,
        std::wstring& outMetadata,
        const std::function<bool()>& shouldCancel = {});

    CallStatus ReencodePngLossless(
        const std::wstring& sourcePath,
        const std::wstring& outputPath,
        int timeoutMs,
        HRESULT& outOperationHr,
        FileIdentityRecord* outIdentity,
        const std::function<bool()>& shouldCancel = {});

    std::uint32_t ForegroundProcessIdForTest() const noexcept;
    std::uint32_t BackgroundProcessIdForTest() const noexcept;
    std::uint64_t ResourceTransferAttemptsForTest() const noexcept;
    void ResetForTest() noexcept;
    void Shutdown() noexcept;

private:
    MediaWorkerClient()
        : foregroundChannel_(L"media_fg", false),
          backgroundChannel_(L"media_bg", true) {}
    ~MediaWorkerClient();

#ifdef _WIN32
    struct WorkerChannel final {
        WorkerChannel(const wchar_t* roleName, bool isBackground) noexcept
            : role(roleName), background(isBackground) {}
        WorkerChannel(const WorkerChannel&) = delete;
        WorkerChannel& operator=(const WorkerChannel&) = delete;

        const wchar_t* role = L"media";
        bool background = false;
        mutable std::mutex ioMutex_{};
        UniqueWinHandle pipe_{};
        UniqueWinHandle process_{};
        UniqueWinHandle job_{};
        DWORD processId_ = 0u;
        RequestId requestId_ = 0u;
    };

    static std::wstring WorkerExecutablePath();
    bool WorkerAliveLocked(const WorkerChannel& ch) const noexcept;
    bool EnsureWorkerLocked(
        WorkerChannel& ch,
        std::wstring& error,
        const std::function<bool()>& shouldCancel);
    bool LaunchWorkerLocked(
        WorkerChannel& ch,
        std::wstring& error,
        const std::function<bool()>& shouldCancel);
    void ResetWorkerLocked(WorkerChannel& ch) noexcept;
    void ShutdownChannelLocked(WorkerChannel& ch) noexcept;
    RequestId NextRequestIdLocked(WorkerChannel& ch) noexcept;
    bool WriteExactLocked(
        WorkerChannel& ch,
        const void* data,
        DWORD bytes,
        DWORD timeoutMs,
        const std::function<bool()>& shouldCancel,
        CallStatus& outStatus,
        std::wstring& error) noexcept;
    bool ReadExactLocked(
        WorkerChannel& ch,
        void* data,
        DWORD bytes,
        DWORD timeoutMs,
        const std::function<bool()>& shouldCancel,
        CallStatus& outStatus,
        std::wstring& error) noexcept;
    CallStatus ReadHeaderLocked(
        WorkerChannel& ch,
        RequestId requestId,
        DWORD timeoutMs,
        const std::function<bool()>& shouldCancel,
        MessageHeader& header,
        std::wstring& error);
    CallStatus ReadErrorLocked(
        WorkerChannel& ch,
        const MessageHeader& header,
        DWORD timeoutMs,
        const std::function<bool()>& shouldCancel,
        HRESULT& outDetailHr,
        std::wstring& error);
    CallStatus ExecuteRawBytesRequest(
        WorkerChannel& ch,
        MessageType type,
        const std::wstring& sourcePath,
        UINT requestedEdge,
        bool allowShellFallback,
        int timeoutMs,
        RawWorkerResult& outResult,
        const std::function<bool()>& shouldCancel);
    bool PullSharedBytesLocked(
        WorkerChannel& ch,
        const RawDataReadyPayload& ready,
        DWORD timeoutMs,
        const std::function<bool()>& shouldCancel,
        std::vector<BYTE>& outBytes);
    void ReleaseWorkerResourceLocked(
        WorkerChannel& ch,
        const ResourceLease& lease) noexcept;

    WorkerChannel foregroundChannel_;
    WorkerChannel backgroundChannel_;
    std::atomic<std::uint64_t> resourceTransferAttempts_{0u};
#endif
};

}  // namespace fasticc::ipc::mediaworker
