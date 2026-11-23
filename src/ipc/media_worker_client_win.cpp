#include "media_worker_client_win.h"

#include "isolated_process_launch.h"
#include "overlapped_pipe_win.h"

#ifdef _WIN32

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <utility>

namespace fasticc::ipc::mediaworker {
namespace {

constexpr DWORD kConnectTimeoutMs = 10000u;
constexpr DWORD kShutdownWriteTimeoutMs = 300u;

bool EnvFlagDisabled(const wchar_t* name) noexcept {
    wchar_t value[16]{};
    const DWORD len = GetEnvironmentVariableW(name, value, static_cast<DWORD>(std::size(value)));
    if (len == 0u || len >= std::size(value)) return false;
    return _wcsicmp(value, L"0") == 0 || _wcsicmp(value, L"false") == 0 || _wcsicmp(value, L"off") == 0;
}

FileIdentityRecord FromWireIdentity(const PngIdentityPayload& wire) noexcept {
    FileIdentityRecord identity{};
    identity.fileSize = wire.fileSize;
    identity.fileIndex = wire.fileIndex;
    identity.changeTime = wire.changeTime;
    identity.volumeSerialNumber = wire.volumeSerialNumber;
    identity.lastWrite.dwLowDateTime = wire.lastWriteLow;
    identity.lastWrite.dwHighDateTime = wire.lastWriteHigh;
    identity.valid = (wire.flags & kPngIdentityValid) != 0u;
    identity.hasStableFileId = (wire.flags & kPngIdentityStableFileId) != 0u;
    identity.hasChangeTime = (wire.flags & kPngIdentityHasChangeTime) != 0u;
    return identity;
}

bool ValidateWireIdentity(const PngIdentityPayload& wire) noexcept {
    if ((wire.flags & ~kPngIdentityKnownFlags) != 0u) return false;
    const FileIdentityRecord id = FromWireIdentity(wire);
    return id.valid && id.hasStableFileId && id.fileIndex != 0u && id.fileSize != 0u;
}

}  // namespace

MediaWorkerClient& MediaWorkerClient::Shared() noexcept {
    static MediaWorkerClient instance;
    return instance;
}

MediaWorkerClient::~MediaWorkerClient() {
    Shutdown();
}

bool MediaWorkerClient::EnabledByEnvironment() noexcept {
    return !EnvFlagDisabled(L"QIEWER_MEDIA_WORKER");
}

std::wstring MediaWorkerClient::WorkerExecutablePath() {
    std::wstring buffer(32768u, L'\0');
    const DWORD count = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (count == 0u || count >= buffer.size()) return {};
    buffer.resize(count);
    const std::size_t slash = buffer.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return L"QiewerMediaWorker.exe";
    buffer.resize(slash + 1u);
    buffer += L"QiewerMediaWorker.exe";
    return buffer;
}

bool MediaWorkerClient::WorkerExecutableAvailable() noexcept {
    try {
        const std::wstring path = WorkerExecutablePath();
        return !path.empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
    } catch (...) {
        return false;
    }
}

bool MediaWorkerClient::WorkerAliveLocked(const WorkerChannel& ch) const noexcept {
    return ch.process_ && WaitForSingleObject(ch.process_.Get(), 0u) == WAIT_TIMEOUT;
}

bool MediaWorkerClient::EnsureWorkerLocked(
    WorkerChannel& ch,
    std::wstring& error,
    const std::function<bool()>& shouldCancel) {
    if (WorkerAliveLocked(ch) && ch.pipe_) return true;
    ResetWorkerLocked(ch);
    if (shouldCancel && shouldCancel()) {
        error = L"Media worker: launch cancelled.";
        return false;
    }
    return LaunchWorkerLocked(ch, error, shouldCancel);
}

bool MediaWorkerClient::LaunchWorkerLocked(
    WorkerChannel& ch,
    std::wstring& error,
    const std::function<bool()>& shouldCancel) {
    const std::wstring workerPath = WorkerExecutablePath();
    if (workerPath.empty() || GetFileAttributesW(workerPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        error = L"Media worker executable is missing.";
        return false;
    }

    const std::wstring pipeName = fasticc::ipc::pipe::MakeUniquePipeName(ch.role);
    UniqueWinHandle serverPipe;
    DWORD pipeErr = ERROR_SUCCESS;
    if (!fasticc::ipc::pipe::CreateServerPipe(pipeName, serverPipe, 65536u, &pipeErr)) {
        error = L"Media worker: failed to create pipe (" + std::to_wstring(pipeErr) + L").";
        return false;
    }

    UniqueWinHandle connectEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!connectEvent) {
        error = L"Media worker: failed to create pipe connect event.";
        return false;
    }
    OVERLAPPED connectOv{};
    connectOv.hEvent = connectEvent.Get();
    bool connectPending = false;
    if (!fasticc::ipc::pipe::StartServerConnect(serverPipe.Get(), connectOv, connectPending, &pipeErr)) {
        error = L"Media worker: ConnectNamedPipe failed (" + std::to_wstring(pipeErr) + L").";
        return false;
    }

    BoundedProcessLaunchOptions launchOptions{};
    launchOptions.applicationPath = workerPath.c_str();
    launchOptions.commandLine = L"\"" + workerPath + L"\" --qiewer-media-worker --pipe \"" + pipeName + L"\"";
    if (ch.background) launchOptions.commandLine += L" --background";
    launchOptions.inheritedHandles = nullptr;
    launchOptions.inheritedHandleCount = 0u;
    launchOptions.priorityClass = BELOW_NORMAL_PRIORITY_CLASS;
    launchOptions.enableEcoQos = ch.background;
    launchOptions.jobLimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    launchOptions.activeProcessLimit = 1u;
    launchOptions.processMemoryLimitBytes = ch.background
        ? kMediaBackgroundMemoryLimitBytes
        : kMediaForegroundMemoryLimitBytes;
    launchOptions.requireJobObject = true;

    BoundedProcessHandles launched{};
    DWORD launchError = ERROR_SUCCESS;
    if (!LaunchBoundedChildProcess(launchOptions, launched, &launchError)) {
        if (connectPending) fasticc::ipc::pipe::CancelAndDrainOverlapped(serverPipe.Get(), connectOv);
        error = L"Media worker: process launch failed (" + std::to_wstring(launchError) + L").";
        return false;
    }
    UniqueWinHandle process(launched.process);
    UniqueWinHandle thread(launched.thread);
    UniqueWinHandle job(launched.job);

    if (connectPending) {
        DWORD waitErr = ERROR_SUCCESS;
        const auto status = fasticc::ipc::pipe::WaitServerConnect(
            serverPipe.Get(), connectOv, kConnectTimeoutMs,
            process.Get(), nullptr, shouldCancel, &waitErr);
        if (status != fasticc::ipc::pipe::IoStatus::Ok) {
            job.Reset();
            if (WaitForSingleObject(process.Get(), 300u) == WAIT_TIMEOUT) {
                TerminateProcess(process.Get(), 0xE014u);
                WaitForSingleObject(process.Get(), 500u);
            }
            error = status == fasticc::ipc::pipe::IoStatus::Cancelled
                ? L"Media worker: launch cancelled."
                : L"Media worker: pipe connect failed.";
            return false;
        }
    }

    ch.pipe_ = std::move(serverPipe);
    ch.process_ = std::move(process);
    ch.job_ = std::move(job);
    ch.processId_ = launched.processId;
    return true;
}

void MediaWorkerClient::ResetWorkerLocked(WorkerChannel& ch) noexcept {
    ch.pipe_.Reset();
    ch.job_.Reset();
    if (ch.process_ && WaitForSingleObject(ch.process_.Get(), 300u) == WAIT_TIMEOUT) {
        TerminateProcess(ch.process_.Get(), 0xE013u);
        WaitForSingleObject(ch.process_.Get(), 500u);
    }
    ch.process_.Reset();
    ch.processId_ = 0u;
}

void MediaWorkerClient::ShutdownChannelLocked(WorkerChannel& ch) noexcept {
    if (WorkerAliveLocked(ch) && ch.pipe_) {
        MessageHeader header{};
        header.version = kMediaProtocolVersion;
        header.type = WireType(MessageType::Shutdown);
        header.payloadSize = 0u;
        header.requestId = NextRequestIdLocked(ch);
        CallStatus ignoredStatus = CallStatus::Success;
        std::wstring ignoredError;
        (void)WriteExactLocked(ch, &header, sizeof(header), kShutdownWriteTimeoutMs, {}, ignoredStatus, ignoredError);
    }
    ResetWorkerLocked(ch);
}

RequestId MediaWorkerClient::NextRequestIdLocked(WorkerChannel& ch) noexcept {
    ++ch.requestId_;
    if (ch.requestId_ == 0u) ++ch.requestId_;
    return ch.requestId_;
}

bool MediaWorkerClient::WriteExactLocked(
    WorkerChannel& ch,
    const void* data,
    DWORD bytes,
    DWORD timeoutMs,
    const std::function<bool()>& shouldCancel,
    CallStatus& outStatus,
    std::wstring& error) noexcept {
    outStatus = CallStatus::Success;
    if (!ch.pipe_) {
        outStatus = CallStatus::TransportFailed;
        error = L"Media worker pipe is closed.";
        return false;
    }
    DWORD code = ERROR_SUCCESS;
    const auto status = fasticc::ipc::pipe::WriteExactOverlapped(
        ch.pipe_.Get(), data, bytes, timeoutMs,
        ch.process_.Get(), nullptr, shouldCancel, &code);
    if (status == fasticc::ipc::pipe::IoStatus::Ok) return true;
    if (status == fasticc::ipc::pipe::IoStatus::Cancelled) {
        outStatus = CallStatus::Cancelled;
        error = L"Media worker write cancelled.";
    } else if (status == fasticc::ipc::pipe::IoStatus::Timeout) {
        outStatus = CallStatus::Timeout;
        error = L"Media worker write timed out.";
    } else {
        outStatus = CallStatus::TransportFailed;
        error = L"Media worker write failed (" + std::to_wstring(code) + L").";
    }
    return false;
}

bool MediaWorkerClient::ReadExactLocked(
    WorkerChannel& ch,
    void* data,
    DWORD bytes,
    DWORD timeoutMs,
    const std::function<bool()>& shouldCancel,
    CallStatus& outStatus,
    std::wstring& error) noexcept {
    outStatus = CallStatus::Success;
    if (!ch.pipe_) {
        outStatus = CallStatus::TransportFailed;
        error = L"Media worker pipe is closed.";
        return false;
    }
    DWORD code = ERROR_SUCCESS;
    const auto status = fasticc::ipc::pipe::ReadExactOverlapped(
        ch.pipe_.Get(), data, bytes, timeoutMs,
        ch.process_.Get(), nullptr, shouldCancel, &code);
    if (status == fasticc::ipc::pipe::IoStatus::Ok) return true;
    if (status == fasticc::ipc::pipe::IoStatus::Cancelled) {
        outStatus = CallStatus::Cancelled;
        error = L"Media worker read cancelled.";
    } else if (status == fasticc::ipc::pipe::IoStatus::Timeout) {
        outStatus = CallStatus::Timeout;
        error = L"Media worker read timed out.";
    } else {
        outStatus = CallStatus::TransportFailed;
        error = L"Media worker read failed (" + std::to_wstring(code) + L").";
    }
    return false;
}

CallStatus MediaWorkerClient::ReadHeaderLocked(
    WorkerChannel& ch,
    RequestId requestId,
    DWORD timeoutMs,
    const std::function<bool()>& shouldCancel,
    MessageHeader& header,
    std::wstring& error) {
    CallStatus status = CallStatus::Success;
    if (!ReadExactLocked(ch, &header, sizeof(header), timeoutMs, shouldCancel, status, error)) {
        return status;
    }
    if (mediaworker::ValidateHeader(header) != ErrorCode::None || header.requestId != requestId) {
        error = L"Media worker: invalid or uncorrelated response header.";
        return CallStatus::TransportFailed;
    }
    return CallStatus::Success;
}

CallStatus MediaWorkerClient::ReadErrorLocked(
    WorkerChannel& ch,
    const MessageHeader& header,
    DWORD timeoutMs,
    const std::function<bool()>& shouldCancel,
    HRESULT& outDetailHr,
    std::wstring& error) {
    outDetailHr = E_FAIL;
    if (header.payloadSize < sizeof(ResultPayload) || header.payloadSize > kMaxControlPayloadBytes) {
        error = L"Media worker: malformed error payload.";
        return CallStatus::TransportFailed;
    }
    ResultPayload payload{};
    CallStatus ioStatus = CallStatus::Success;
    if (!ReadExactLocked(ch, &payload, sizeof(payload), timeoutMs, shouldCancel, ioStatus, error)) {
        return ioStatus;
    }
    const std::uint64_t textBytes64 = static_cast<std::uint64_t>(payload.messageChars) * sizeof(wchar_t);
    if (payload.messageChars > kMaxErrorChars ||
        sizeof(payload) + textBytes64 != header.payloadSize) {
        error = L"Media worker: malformed error message.";
        return CallStatus::TransportFailed;
    }
    std::wstring msg(payload.messageChars, L'\0');
    if (textBytes64 > 0u &&
        !ReadExactLocked(ch, msg.data(), static_cast<DWORD>(textBytes64), timeoutMs, shouldCancel, ioStatus, error)) {
        return ioStatus;
    }
    outDetailHr = static_cast<HRESULT>(payload.detailHr);
    error = msg.empty() ? L"Media worker request failed." : std::move(msg);
    if (payload.status == Status::Cancelled) return CallStatus::Cancelled;
    return CallStatus::OperationFailed;
}

bool MediaWorkerClient::PullSharedBytesLocked(
    WorkerChannel& ch,
    const RawDataReadyPayload& ready,
    DWORD timeoutMs,
    const std::function<bool()>& shouldCancel,
    std::vector<BYTE>& outBytes) {
    (void)timeoutMs;
    outBytes.clear();
    if (!ch.process_) return false;
    if (shouldCancel && shouldCancel()) return false;
    HANDLE workerHandle = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(ready.lease.handleValue));
    if (workerHandle == nullptr || workerHandle == INVALID_HANDLE_VALUE) return false;
    resourceTransferAttempts_.fetch_add(1u, std::memory_order_relaxed);
    HANDLE localHandle = nullptr;
    if (!DuplicateHandle(
            ch.process_.Get(), workerHandle, GetCurrentProcess(), &localHandle,
            0u, FALSE, DUPLICATE_SAME_ACCESS) || !localHandle) {
        return false;
    }
    CpuSharedSurface surface = CpuSharedSurface::OpenInherited(localHandle, ready.lease.byteSize);
    if (!surface.IsValid() || ready.byteSize > surface.ByteSize()) {
        if (!surface.IsValid() && localHandle) CloseHandle(localHandle);
        return false;
    }
    try {
        outBytes.resize(ready.byteSize);
        if (ready.byteSize > 0u) {
            std::memcpy(outBytes.data(), surface.Data(), ready.byteSize);
        }
    } catch (...) {
        outBytes.clear();
        return false;
    }
    return true;
}

void MediaWorkerClient::ReleaseWorkerResourceLocked(
    WorkerChannel& ch,
    const ResourceLease& lease) noexcept {
    if (!WorkerAliveLocked(ch) || !ch.pipe_) return;
    ResourceReleasePayload rel{lease.resourceId, lease.leaseId};
    MessageHeader hdr{};
    hdr.version = kMediaProtocolVersion;
    hdr.type = WireType(MessageType::ReleaseResource);
    hdr.payloadSize = sizeof(rel);
    hdr.requestId = NextRequestIdLocked(ch);
    CallStatus st = CallStatus::Success;
    std::wstring err;
    if (!WriteExactLocked(ch, &hdr, sizeof(hdr), 500u, {}, st, err) ||
        !WriteExactLocked(ch, &rel, sizeof(rel), 500u, {}, st, err)) {
        ResetWorkerLocked(ch);
    }
}

CallStatus MediaWorkerClient::ExecuteRawBytesRequest(
    WorkerChannel& ch,
    MessageType type,
    const std::wstring& sourcePath,
    UINT requestedEdge,
    bool allowShellFallback,
    int timeoutMs,
    RawWorkerResult& outResult,
    const std::function<bool()>& shouldCancel) {
    outResult = {};
    if (!EnabledByEnvironment()) return CallStatus::Disabled;
    if (!WorkerExecutableAvailable()) return CallStatus::WorkerUnavailable;
    if (shouldCancel && shouldCancel()) {
        outResult.cancelled = true;
        outResult.result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
        return CallStatus::Cancelled;
    }
    if (sourcePath.empty() || sourcePath.size() > kMaxPathChars) {
        outResult.result = E_INVALIDARG;
        outResult.failureKind = RawWorkerFailureKind::OutputFailure;
        return CallStatus::OperationFailed;
    }

    const ULONGLONG startedAt = GetTickCount64();
    const DWORD boundedTimeoutMs = static_cast<DWORD>(std::clamp(timeoutMs, 1000, 300000));
    std::lock_guard<std::mutex> lock(ch.ioMutex_);

    // Allow at most one transparent relaunch if the previous idle worker exited cleanly (exit code 0).
    for (int attempt = 0; attempt < 2; ++attempt) {
        std::wstring error;
        if (!EnsureWorkerLocked(ch, error, shouldCancel)) {
            if (shouldCancel && shouldCancel()) {
                outResult.cancelled = true;
                outResult.result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                return CallStatus::Cancelled;
            }
            outResult.result = E_FAIL;
            outResult.failureKind = RawWorkerFailureKind::ProcessFailure;
            return CallStatus::WorkerUnavailable;
        }

        const RequestId requestId = NextRequestIdLocked(ch);
        RawPathRequestPayload req{};
        req.requestedEdge = requestedEdge;
        req.pathChars = static_cast<std::uint32_t>(sourcePath.size());
        req.allowShellFallback = allowShellFallback ? 1u : 0u;
        const DWORD pathBytes = req.pathChars * static_cast<DWORD>(sizeof(wchar_t));
        MessageHeader hdr{};
        hdr.version = kMediaProtocolVersion;
        hdr.type = WireType(type);
        hdr.payloadSize = sizeof(req) + pathBytes;
        hdr.requestId = requestId;

        CallStatus ioStatus = CallStatus::Success;
        if (!WriteExactLocked(ch, &hdr, sizeof(hdr), boundedTimeoutMs, shouldCancel, ioStatus, error) ||
            !WriteExactLocked(ch, &req, sizeof(req), boundedTimeoutMs, shouldCancel, ioStatus, error) ||
            !WriteExactLocked(ch, sourcePath.data(), pathBytes, boundedTimeoutMs, shouldCancel, ioStatus, error)) {
            DWORD exitCode = STILL_ACTIVE;
            const bool cleanIdleExit = attempt == 0 && ioStatus == CallStatus::TransportFailed &&
                ch.process_ && GetExitCodeProcess(ch.process_.Get(), &exitCode) && exitCode == 0u;
            ResetWorkerLocked(ch);
            if (cleanIdleExit) continue;
            if (ioStatus == CallStatus::Cancelled) {
                outResult.cancelled = true;
                outResult.result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
            } else if (ioStatus == CallStatus::Timeout) {
                outResult.timedOut = true;
                outResult.result = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            } else {
                outResult.result = E_FAIL;
                outResult.failureKind = RawWorkerFailureKind::ProcessFailure;
            }
            outResult.totalElapsedMs = GetTickCount64() - startedAt;
            return ioStatus;
        }

        const ULONGLONG waitStarted = GetTickCount64();
        MessageHeader replyHdr{};
        const CallStatus hdrStatus = ReadHeaderLocked(ch, requestId, boundedTimeoutMs, shouldCancel, replyHdr, error);
        outResult.workerWaitMs = GetTickCount64() - waitStarted;
        if (hdrStatus != CallStatus::Success) {
            DWORD exitCode = STILL_ACTIVE;
            const bool cleanIdleExit = attempt == 0 && hdrStatus == CallStatus::TransportFailed &&
                ch.process_ && GetExitCodeProcess(ch.process_.Get(), &exitCode) && exitCode == 0u;
            ResetWorkerLocked(ch);
            if (cleanIdleExit) continue;
            if (hdrStatus == CallStatus::Cancelled) {
                outResult.cancelled = true;
                outResult.result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
            } else if (hdrStatus == CallStatus::Timeout) {
                outResult.timedOut = true;
                outResult.result = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            } else {
                outResult.result = E_FAIL;
                outResult.failureKind = RawWorkerFailureKind::ProcessFailure;
            }
            outResult.totalElapsedMs = GetTickCount64() - startedAt;
            return hdrStatus;
        }

        if (MediaType(replyHdr) == MessageType::Error) {
            HRESULT detailHr = E_FAIL;
            const CallStatus errStatus = ReadErrorLocked(ch, replyHdr, boundedTimeoutMs, shouldCancel, detailHr, error);
            if (errStatus == CallStatus::TransportFailed || errStatus == CallStatus::Cancelled || errStatus == CallStatus::Timeout) {
                ResetWorkerLocked(ch);
            }
            if (errStatus == CallStatus::Cancelled) {
                outResult.cancelled = true;
                outResult.result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                return CallStatus::Cancelled;
            }
            if (errStatus == CallStatus::Timeout) {
                outResult.timedOut = true;
                outResult.result = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
                return CallStatus::Timeout;
            }
            outResult.result = FAILED(detailHr) ? detailHr : E_FAIL;
            outResult.failureKind = detailHr == WINCODEC_ERR_COMPONENTNOTFOUND
                ? RawWorkerFailureKind::StableUnsupported
                : RawWorkerFailureKind::OutputFailure;
            outResult.totalElapsedMs = GetTickCount64() - startedAt;
            return errStatus;
        }

        if (MediaType(replyHdr) != MessageType::RawDataReady ||
            replyHdr.payloadSize != sizeof(RawDataReadyPayload)) {
            ResetWorkerLocked(ch);
            outResult.result = E_FAIL;
            outResult.failureKind = RawWorkerFailureKind::ProcessFailure;
            outResult.totalElapsedMs = GetTickCount64() - startedAt;
            return CallStatus::TransportFailed;
        }

        RawDataReadyPayload ready{};
        CallStatus payloadStatus = CallStatus::Success;
        if (!ReadExactLocked(ch, &ready, sizeof(ready), boundedTimeoutMs, shouldCancel, payloadStatus, error)) {
            ResetWorkerLocked(ch);
            if (payloadStatus == CallStatus::Cancelled) {
                outResult.cancelled = true;
                outResult.result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
            } else if (payloadStatus == CallStatus::Timeout) {
                outResult.timedOut = true;
                outResult.result = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            } else {
                outResult.result = E_FAIL;
                outResult.failureKind = RawWorkerFailureKind::ProcessFailure;
            }
            outResult.totalElapsedMs = GetTickCount64() - startedAt;
            return payloadStatus;
        }

        if (ValidateRawDataReadyPayload(ready, replyHdr.payloadSize) != ErrorCode::None) {
            ResetWorkerLocked(ch);
            outResult.result = E_FAIL;
            outResult.failureKind = RawWorkerFailureKind::ProcessFailure;
            outResult.totalElapsedMs = GetTickCount64() - startedAt;
            return CallStatus::TransportFailed;
        }

        const ULONGLONG readStarted = GetTickCount64();
        const bool pulled = PullSharedBytesLocked(ch, ready, boundedTimeoutMs, shouldCancel, outResult.encodedPreview);
        outResult.outputReadMs = GetTickCount64() - readStarted;
        ReleaseWorkerResourceLocked(ch, ready.lease);
        if (!pulled || (shouldCancel && shouldCancel())) {
            outResult.encodedPreview.clear();
            if (shouldCancel && shouldCancel()) {
                outResult.cancelled = true;
                outResult.result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                outResult.totalElapsedMs = GetTickCount64() - startedAt;
                return CallStatus::Cancelled;
            }
            outResult.result = E_FAIL;
            outResult.failureKind = RawWorkerFailureKind::OutputFailure;
            outResult.totalElapsedMs = GetTickCount64() - startedAt;
            return CallStatus::OperationFailed;
        }

        outResult.result = static_cast<HRESULT>(ready.hresult);
        outResult.previewSource = ready.previewSource <= static_cast<std::uint32_t>(RawWorkerPreviewSource::WicRawDeveloped)
            ? static_cast<RawWorkerPreviewSource>(ready.previewSource)
            : RawWorkerPreviewSource::Unknown;
        outResult.containerOrientation = ready.containerOrientation;
        outResult.failureKind = ready.failureKind <= static_cast<std::uint32_t>(RawWorkerFailureKind::StableUnsupported)
            ? static_cast<RawWorkerFailureKind>(ready.failureKind)
            : RawWorkerFailureKind::None;
        outResult.totalElapsedMs = GetTickCount64() - startedAt;
        return SUCCEEDED(outResult.result) ? CallStatus::Success : CallStatus::OperationFailed;
    }

    outResult.result = E_FAIL;
    outResult.failureKind = RawWorkerFailureKind::ProcessFailure;
    outResult.totalElapsedMs = GetTickCount64() - startedAt;
    return CallStatus::WorkerUnavailable;
}

CallStatus MediaWorkerClient::DecodeRawPreview(
    const std::wstring& sourcePath,
    int timeoutMs,
    bool allowShellFallback,
    UINT requestedEdge,
    bool backgroundLane,
    RawWorkerResult& outResult,
    const std::function<bool()>& shouldCancel) {
    WorkerChannel& ch = backgroundLane ? backgroundChannel_ : foregroundChannel_;
    return ExecuteRawBytesRequest(
        ch, MessageType::DecodeRawPreview, sourcePath, requestedEdge, allowShellFallback,
        timeoutMs, outResult, shouldCancel);
}

CallStatus MediaWorkerClient::DecodeRawFull(
    const std::wstring& sourcePath,
    int timeoutMs,
    RawWorkerResult& outResult,
    const std::function<bool()>& shouldCancel) {
    return ExecuteRawBytesRequest(
        foregroundChannel_, MessageType::DecodeRawFull, sourcePath, 0u, false,
        timeoutMs, outResult, shouldCancel);
}

CallStatus MediaWorkerClient::DecodeRawColorDraft(
    const std::wstring& sourcePath,
    int timeoutMs,
    RawWorkerResult& outResult,
    const std::function<bool()>& shouldCancel) {
    return ExecuteRawBytesRequest(
        foregroundChannel_, MessageType::DecodeRawColorDraft, sourcePath, 0u, false,
        timeoutMs, outResult, shouldCancel);
}

CallStatus MediaWorkerClient::ReadRawShootingMetadata(
    const std::wstring& sourcePath,
    int timeoutMs,
    std::wstring& outMetadata,
    const std::function<bool()>& shouldCancel) {
    outMetadata.clear();
    RawWorkerResult raw;
    const CallStatus status = ExecuteRawBytesRequest(
        foregroundChannel_, MessageType::ReadRawMetadata, sourcePath, 0u, false,
        timeoutMs, raw, shouldCancel);
    if (status == CallStatus::Success && !raw.encodedPreview.empty() &&
        raw.encodedPreview.size() % sizeof(wchar_t) == 0u) {
        outMetadata.resize(raw.encodedPreview.size() / sizeof(wchar_t));
        std::memcpy(outMetadata.data(), raw.encodedPreview.data(), raw.encodedPreview.size());
    }
    return status;
}

CallStatus MediaWorkerClient::ReencodePngLossless(
    const std::wstring& sourcePath,
    const std::wstring& outputPath,
    int timeoutMs,
    HRESULT& outOperationHr,
    FileIdentityRecord* outIdentity,
    const std::function<bool()>& shouldCancel) {
    outOperationHr = E_FAIL;
    if (outIdentity) *outIdentity = {};
    if (!EnabledByEnvironment()) return CallStatus::Disabled;
    if (!WorkerExecutableAvailable()) return CallStatus::WorkerUnavailable;
    if (shouldCancel && shouldCancel()) {
        outOperationHr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
        return CallStatus::Cancelled;
    }
    if (sourcePath.empty() || outputPath.empty() ||
        sourcePath.size() > kMaxPathChars || outputPath.size() > kMaxPathChars) {
        outOperationHr = E_INVALIDARG;
        return CallStatus::OperationFailed;
    }
    const std::uint64_t totalCharsBytes =
        (static_cast<std::uint64_t>(sourcePath.size()) + static_cast<std::uint64_t>(outputPath.size())) *
        sizeof(wchar_t);
    if (sizeof(PngReencodeRequestPayload) + totalCharsBytes > kMaxControlPayloadBytes) {
        outOperationHr = E_INVALIDARG;
        return CallStatus::OperationFailed;
    }

    const DWORD boundedTimeoutMs = static_cast<DWORD>(std::clamp(timeoutMs, 1000, 300000));
    WorkerChannel& ch = foregroundChannel_;
    std::lock_guard<std::mutex> lock(ch.ioMutex_);

    for (int attempt = 0; attempt < 2; ++attempt) {
        std::wstring error;
        if (!EnsureWorkerLocked(ch, error, shouldCancel)) {
            if (shouldCancel && shouldCancel()) {
                outOperationHr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                return CallStatus::Cancelled;
            }
            return CallStatus::WorkerUnavailable;
        }

        const RequestId requestId = NextRequestIdLocked(ch);
        PngReencodeRequestPayload req{};
        req.sourceChars = static_cast<std::uint32_t>(sourcePath.size());
        req.outputChars = static_cast<std::uint32_t>(outputPath.size());
        const DWORD srcBytes = req.sourceChars * static_cast<DWORD>(sizeof(wchar_t));
        const DWORD outBytes = req.outputChars * static_cast<DWORD>(sizeof(wchar_t));

        MessageHeader hdr{};
        hdr.version = kMediaProtocolVersion;
        hdr.type = WireType(MessageType::ReencodePng);
        hdr.payloadSize = static_cast<std::uint32_t>(sizeof(req) + srcBytes + outBytes);
        hdr.requestId = requestId;

        CallStatus ioStatus = CallStatus::Success;
        if (!WriteExactLocked(ch, &hdr, sizeof(hdr), boundedTimeoutMs, shouldCancel, ioStatus, error) ||
            !WriteExactLocked(ch, &req, sizeof(req), boundedTimeoutMs, shouldCancel, ioStatus, error) ||
            !WriteExactLocked(ch, sourcePath.data(), srcBytes, boundedTimeoutMs, shouldCancel, ioStatus, error) ||
            !WriteExactLocked(ch, outputPath.data(), outBytes, boundedTimeoutMs, shouldCancel, ioStatus, error)) {
            DWORD exitCode = STILL_ACTIVE;
            const bool cleanIdleExit = attempt == 0 && ioStatus == CallStatus::TransportFailed &&
                ch.process_ && GetExitCodeProcess(ch.process_.Get(), &exitCode) && exitCode == 0u;
            ResetWorkerLocked(ch);
            if (cleanIdleExit) continue;
            if (ioStatus == CallStatus::Cancelled) outOperationHr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
            else if (ioStatus == CallStatus::Timeout) outOperationHr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            return ioStatus;
        }

        MessageHeader replyHdr{};
        const CallStatus hdrStatus = ReadHeaderLocked(ch, requestId, boundedTimeoutMs, shouldCancel, replyHdr, error);
        if (hdrStatus != CallStatus::Success) {
            DWORD exitCode = STILL_ACTIVE;
            const bool cleanIdleExit = attempt == 0 && hdrStatus == CallStatus::TransportFailed &&
                ch.process_ && GetExitCodeProcess(ch.process_.Get(), &exitCode) && exitCode == 0u;
            ResetWorkerLocked(ch);
            if (cleanIdleExit) continue;
            if (hdrStatus == CallStatus::Cancelled) outOperationHr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
            else if (hdrStatus == CallStatus::Timeout) outOperationHr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            return hdrStatus;
        }

        if (MediaType(replyHdr) == MessageType::Error) {
            HRESULT detailHr = E_FAIL;
            const CallStatus errStatus = ReadErrorLocked(ch, replyHdr, boundedTimeoutMs, shouldCancel, detailHr, error);
            if (errStatus == CallStatus::TransportFailed || errStatus == CallStatus::Cancelled || errStatus == CallStatus::Timeout) {
                ResetWorkerLocked(ch);
            }
            outOperationHr = detailHr;
            return errStatus;
        }

        if (MediaType(replyHdr) != MessageType::PngReencodeReady ||
            replyHdr.payloadSize != sizeof(PngReencodeReadyPayload)) {
            ResetWorkerLocked(ch);
            return CallStatus::TransportFailed;
        }

        PngReencodeReadyPayload ready{};
        CallStatus payloadStatus = CallStatus::Success;
        if (!ReadExactLocked(ch, &ready, sizeof(ready), boundedTimeoutMs, shouldCancel, payloadStatus, error)) {
            ResetWorkerLocked(ch);
            if (payloadStatus == CallStatus::Cancelled) outOperationHr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
            else if (payloadStatus == CallStatus::Timeout) outOperationHr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            return payloadStatus;
        }

        outOperationHr = static_cast<HRESULT>(ready.hresult);
        if (SUCCEEDED(outOperationHr)) {
            if (!ValidateWireIdentity(ready.outputIdentity)) {
                outOperationHr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
                return CallStatus::OperationFailed;
            }
            if (outIdentity) *outIdentity = FromWireIdentity(ready.outputIdentity);
            return CallStatus::Success;
        }
        return CallStatus::OperationFailed;
    }
    return CallStatus::WorkerUnavailable;
}

std::uint32_t MediaWorkerClient::ForegroundProcessIdForTest() const noexcept {
    std::lock_guard<std::mutex> lock(foregroundChannel_.ioMutex_);
    return WorkerAliveLocked(foregroundChannel_) ? foregroundChannel_.processId_ : 0u;
}

std::uint32_t MediaWorkerClient::BackgroundProcessIdForTest() const noexcept {
    std::lock_guard<std::mutex> lock(backgroundChannel_.ioMutex_);
    return WorkerAliveLocked(backgroundChannel_) ? backgroundChannel_.processId_ : 0u;
}

std::uint64_t MediaWorkerClient::ResourceTransferAttemptsForTest() const noexcept {
    return resourceTransferAttempts_.load(std::memory_order_acquire);
}

void MediaWorkerClient::ResetForTest() noexcept {
    {
        std::lock_guard<std::mutex> lock(foregroundChannel_.ioMutex_);
        ResetWorkerLocked(foregroundChannel_);
    }
    {
        std::lock_guard<std::mutex> lock(backgroundChannel_.ioMutex_);
        ResetWorkerLocked(backgroundChannel_);
    }
}

void MediaWorkerClient::Shutdown() noexcept {
    {
        std::lock_guard<std::mutex> lock(foregroundChannel_.ioMutex_);
        ShutdownChannelLocked(foregroundChannel_);
    }
    {
        std::lock_guard<std::mutex> lock(backgroundChannel_.ioMutex_);
        ShutdownChannelLocked(backgroundChannel_);
    }
}

#endif  // _WIN32

}  // namespace fasticc::ipc::mediaworker
