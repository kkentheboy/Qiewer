#include "restore_worker_client_win.h"

#include "isolated_process_launch.h"
#include "overlapped_pipe_win.h"

#ifdef _WIN32

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <utility>

namespace fasticc::ipc::restoreworker {
namespace {

constexpr DWORD kConnectTimeoutMs = 10000u;
constexpr DWORD kControlTimeoutMs = 15000u;
constexpr DWORD kExecuteTimeoutMs = 120000u;
constexpr DWORD kShutdownWriteTimeoutMs = 300u;

bool EnvFlagDisabled(const wchar_t* name) noexcept {
    wchar_t value[16]{};
    const DWORD len = GetEnvironmentVariableW(name, value, static_cast<DWORD>(std::size(value)));
    if (len == 0u || len >= std::size(value)) return false;
    return _wcsicmp(value, L"0") == 0 || _wcsicmp(value, L"false") == 0 || _wcsicmp(value, L"off") == 0;
}

std::string BoundedChars(const char* value, std::size_t capacity) {
    if (!value || capacity == 0u) return {};
    std::size_t n = 0u;
    while (n < capacity && value[n] != '\0') ++n;
    return std::string(value, n);
}

RestoreSdkRunStatus FromWireStatus(Status status) noexcept {
    switch (status) {
    case Status::Ok:
        return RestoreSdkRunStatus::Success;
    case Status::Cancelled:
        return RestoreSdkRunStatus::Cancelled;
    case Status::Unavailable:
        return RestoreSdkRunStatus::Unavailable;
    default:
        return RestoreSdkRunStatus::Failed;
    }
}

}  // namespace

bool RestoreWorkerClient::EnabledByEnvironment() noexcept {
    return !EnvFlagDisabled(L"QIEWER_RESTORE_WORKER");
}

std::wstring RestoreWorkerClient::WorkerExecutablePath() {
    std::wstring buffer(32768u, L'\0');
    const DWORD count = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (count == 0u || count >= buffer.size()) return {};
    buffer.resize(count);
    const std::size_t slash = buffer.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return L"QiewerRestoreWorker.exe";
    buffer.resize(slash + 1u);
    buffer += L"QiewerRestoreWorker.exe";
    return buffer;
}

bool RestoreWorkerClient::WorkerExecutableAvailable() noexcept {
    try {
        const std::wstring path = WorkerExecutablePath();
        return !path.empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
    } catch (...) {
        return false;
    }
}

bool RestoreWorkerClient::WorkerAliveLocked() const noexcept {
    return process_ && WaitForSingleObject(process_.Get(), 0u) == WAIT_TIMEOUT;
}

bool RestoreWorkerClient::EnsureWorkerLocked(
    std::string& error,
    const std::function<bool()>& shouldCancel) {
    if (WorkerAliveLocked() && pipe_) return true;
    ResetWorkerLocked();
    if (shouldCancel && shouldCancel()) {
        error = "Restore worker launch cancelled";
        return false;
    }
    return LaunchWorkerLocked(error, shouldCancel);
}

bool RestoreWorkerClient::LaunchWorkerLocked(
    std::string& error,
    const std::function<bool()>& shouldCancel) {
    const std::wstring workerPath = WorkerExecutablePath();
    if (workerPath.empty() || GetFileAttributesW(workerPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        error = "QiewerRestoreWorker.exe is missing";
        return false;
    }

    const std::wstring pipeName = fasticc::ipc::pipe::MakeUniquePipeName(L"restore");
    UniqueWinHandle serverPipe;
    DWORD pipeErr = ERROR_SUCCESS;
    if (!fasticc::ipc::pipe::CreateServerPipe(pipeName, serverPipe, 65536u, &pipeErr)) {
        error = "Restore worker: failed to create pipe";
        return false;
    }

    UniqueWinHandle connectEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!connectEvent) {
        error = "Restore worker: failed to create pipe connect event";
        return false;
    }
    OVERLAPPED connectOv{};
    connectOv.hEvent = connectEvent.Get();
    bool connectPending = false;
    if (!fasticc::ipc::pipe::StartServerConnect(serverPipe.Get(), connectOv, connectPending, &pipeErr)) {
        error = "Restore worker: ConnectNamedPipe failed";
        return false;
    }

    BoundedProcessLaunchOptions launchOptions{};
    launchOptions.applicationPath = workerPath.c_str();
    launchOptions.commandLine = L"\"" + workerPath + L"\" --qiewer-restore-worker --pipe \"" + pipeName + L"\"";
    launchOptions.inheritedHandles = nullptr;
    launchOptions.inheritedHandleCount = 0u;
    launchOptions.priorityClass = BELOW_NORMAL_PRIORITY_CLASS;
    launchOptions.enableEcoQos = false;
    launchOptions.jobLimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    launchOptions.activeProcessLimit = 1u;
    launchOptions.processMemoryLimitBytes = kRestoreWorkerMemoryLimitBytes;
    launchOptions.requireJobObject = true;

    BoundedProcessHandles launched{};
    DWORD launchError = ERROR_SUCCESS;
    if (!LaunchBoundedChildProcess(launchOptions, launched, &launchError)) {
        if (connectPending) fasticc::ipc::pipe::CancelAndDrainOverlapped(serverPipe.Get(), connectOv);
        error = "Restore worker: process launch failed";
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
                TerminateProcess(process.Get(), 0xE024u);
                WaitForSingleObject(process.Get(), 500u);
            }
            error = status == fasticc::ipc::pipe::IoStatus::Cancelled
                ? "Restore worker launch cancelled"
                : "Restore worker pipe connect failed";
            return false;
        }
    }

    pipe_ = std::move(serverPipe);
    process_ = std::move(process);
    job_ = std::move(job);
    processId_ = launched.processId;
    return true;
}

void RestoreWorkerClient::ResetWorkerLocked() noexcept {
    pipe_.Reset();
    job_.Reset();
    if (process_ && WaitForSingleObject(process_.Get(), 300u) == WAIT_TIMEOUT) {
        TerminateProcess(process_.Get(), 0xE023u);
        WaitForSingleObject(process_.Get(), 500u);
    }
    process_.Reset();
    processId_ = 0u;
}

RequestId RestoreWorkerClient::NextRequestIdLocked() noexcept {
    ++requestId_;
    if (requestId_ == 0u) ++requestId_;
    return requestId_;
}

bool RestoreWorkerClient::WriteExactLocked(
    const void* data,
    DWORD bytes,
    DWORD timeoutMs,
    const std::function<bool()>& shouldCancel,
    TransportOutcome& outOutcome,
    std::string& error) noexcept {
    if (!pipe_) {
        outOutcome = TransportOutcome::TransportFailed;
        error = "Restore worker pipe is closed";
        return false;
    }
    DWORD code = ERROR_SUCCESS;
    const auto status = fasticc::ipc::pipe::WriteExactOverlapped(
        pipe_.Get(), data, bytes, timeoutMs,
        process_.Get(), nullptr, shouldCancel, &code);
    if (status == fasticc::ipc::pipe::IoStatus::Ok) return true;
    outOutcome = status == fasticc::ipc::pipe::IoStatus::Cancelled
        ? TransportOutcome::Cancelled
        : TransportOutcome::TransportFailed;
    error = status == fasticc::ipc::pipe::IoStatus::Cancelled
        ? "Restore worker write cancelled"
        : "Restore worker pipe write failed";
    return false;
}

bool RestoreWorkerClient::ReadExactLocked(
    void* data,
    DWORD bytes,
    DWORD timeoutMs,
    const std::function<bool()>& shouldCancel,
    TransportOutcome& outOutcome,
    std::string& error) noexcept {
    if (!pipe_) {
        outOutcome = TransportOutcome::TransportFailed;
        error = "Restore worker pipe is closed";
        return false;
    }
    DWORD code = ERROR_SUCCESS;
    const auto status = fasticc::ipc::pipe::ReadExactOverlapped(
        pipe_.Get(), data, bytes, timeoutMs,
        process_.Get(), nullptr, shouldCancel, &code);
    if (status == fasticc::ipc::pipe::IoStatus::Ok) return true;
    outOutcome = status == fasticc::ipc::pipe::IoStatus::Cancelled
        ? TransportOutcome::Cancelled
        : TransportOutcome::TransportFailed;
    error = status == fasticc::ipc::pipe::IoStatus::Cancelled
        ? "Restore worker read cancelled"
        : "Restore worker pipe read failed";
    return false;
}

bool RestoreWorkerClient::ReadHeaderLocked(
    RequestId requestId,
    DWORD timeoutMs,
    const std::function<bool()>& shouldCancel,
    MessageHeader& header,
    TransportOutcome& outOutcome,
    std::string& error) {
    if (!ReadExactLocked(&header, sizeof(header), timeoutMs, shouldCancel, outOutcome, error)) {
        return false;
    }
    if (restoreworker::ValidateHeader(header) != ErrorCode::None || header.requestId != requestId) {
        outOutcome = TransportOutcome::TransportFailed;
        error = "Restore worker returned invalid or stale header";
        return false;
    }
    return true;
}

void RestoreWorkerClient::ReleaseWorkerBufferLocked(const ResourceLease& lease) noexcept {
    if (!WorkerAliveLocked() || !pipe_) return;
    ResourceReleasePayload rel{lease.resourceId, lease.leaseId};
    MessageHeader hdr{};
    hdr.version = kRestoreProtocolVersion;
    hdr.type = WireType(MessageType::ReleaseResource);
    hdr.payloadSize = sizeof(rel);
    hdr.requestId = NextRequestIdLocked();
    TransportOutcome ignoredOutcome = TransportOutcome::TransportFailed;
    std::string ignoredError;
    if (!WriteExactLocked(&hdr, sizeof(hdr), 500u, {}, ignoredOutcome, ignoredError) ||
        !WriteExactLocked(&rel, sizeof(rel), 500u, {}, ignoredOutcome, ignoredError)) {
        ResetWorkerLocked();
    }
}

TransportOutcome RestoreWorkerClient::ProcessBgr8(
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t inputStrideBytes,
    const std::uint8_t* inputBgr8,
    std::uint32_t outputStrideBytes,
    std::uint8_t* outputBgr8,
    RestoreSdkRunStatus& outStatus,
    RestoreSdkDiagnostics& outDiagnostics,
    const std::function<bool()>& shouldCancel) {
    outDiagnostics = {};
    outStatus = RestoreSdkRunStatus::Failed;

    if (!EnabledByEnvironment()) {
        outStatus = RestoreSdkRunStatus::Unavailable;
        return TransportOutcome::Disabled;
    }
    if (!WorkerExecutableAvailable()) {
        outStatus = RestoreSdkRunStatus::Unavailable;
        return TransportOutcome::WorkerExecutableMissing;
    }
    if (!inputBgr8 || !outputBgr8 || width == 0u || height == 0u) {
        outDiagnostics.error = "Restore worker requires valid BGR8 buffers";
        return TransportOutcome::Completed;
    }
    const std::uint64_t rowBytes64 = static_cast<std::uint64_t>(width) * 3u;
    if (inputStrideBytes < rowBytes64 || outputStrideBytes < rowBytes64 ||
        rowBytes64 > std::numeric_limits<std::uint32_t>::max()) {
        outDiagnostics.error = "Restore worker invalid row stride";
        return TransportOutcome::Completed;
    }
    const std::uint64_t tightStride = rowBytes64;
    const std::uint64_t frameBytes64 = tightStride * height;
    const std::uint64_t totalBytes64 = frameBytes64 * 2u;
    if (frameBytes64 == 0u || frameBytes64 > std::numeric_limits<std::uint32_t>::max() ||
        totalBytes64 > kMaxRestoreSurfaceBytes) {
        outDiagnostics.error = "Restore surface exceeds IPC shared buffer limit";
        return TransportOutcome::Completed;
    }
    if (shouldCancel && shouldCancel()) {
        outStatus = RestoreSdkRunStatus::Cancelled;
        return TransportOutcome::Cancelled;
    }

    std::lock_guard<std::mutex> lock(ioMutex_);
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!EnsureWorkerLocked(outDiagnostics.error, shouldCancel)) {
            if (shouldCancel && shouldCancel()) {
                outStatus = RestoreSdkRunStatus::Cancelled;
                return TransportOutcome::Cancelled;
            }
            return TransportOutcome::TransportFailed;
        }

        // Step 1: Ask worker to allocate un-inherited shared mapping, then host pulls handle.
        const RequestId prepReqId = NextRequestIdLocked();
        PrepareBufferPayload prepPayload{totalBytes64};
        MessageHeader prepHdr{};
        prepHdr.version = kRestoreProtocolVersion;
        prepHdr.type = WireType(MessageType::PrepareBuffer);
        prepHdr.payloadSize = sizeof(prepPayload);
        prepHdr.requestId = prepReqId;

        TransportOutcome ioOutcome = TransportOutcome::TransportFailed;
        if (!WriteExactLocked(&prepHdr, sizeof(prepHdr), kControlTimeoutMs, shouldCancel, ioOutcome, outDiagnostics.error) ||
            !WriteExactLocked(&prepPayload, sizeof(prepPayload), kControlTimeoutMs, shouldCancel, ioOutcome, outDiagnostics.error)) {
            DWORD exitCode = STILL_ACTIVE;
            const bool cleanIdleExit = attempt == 0 && ioOutcome == TransportOutcome::TransportFailed &&
                process_ && GetExitCodeProcess(process_.Get(), &exitCode) && exitCode == 0u;
            ResetWorkerLocked();
            if (cleanIdleExit) continue;
            if (ioOutcome == TransportOutcome::Cancelled) outStatus = RestoreSdkRunStatus::Cancelled;
            return ioOutcome;
        }

        MessageHeader prepReplyHdr{};
        if (!ReadHeaderLocked(prepReqId, kControlTimeoutMs, shouldCancel, prepReplyHdr, ioOutcome, outDiagnostics.error)) {
            DWORD exitCode = STILL_ACTIVE;
            const bool cleanIdleExit = attempt == 0 && ioOutcome == TransportOutcome::TransportFailed &&
                process_ && GetExitCodeProcess(process_.Get(), &exitCode) && exitCode == 0u;
            ResetWorkerLocked();
            if (cleanIdleExit) continue;
            if (ioOutcome == TransportOutcome::Cancelled) outStatus = RestoreSdkRunStatus::Cancelled;
            return ioOutcome;
        }
        if (RestoreType(prepReplyHdr) != MessageType::BufferReady ||
            prepReplyHdr.payloadSize != sizeof(BufferReadyPayload)) {
            ResetWorkerLocked();
            outDiagnostics.error = "Restore worker: unexpected PrepareBuffer reply";
            return TransportOutcome::TransportFailed;
        }
        BufferReadyPayload bufferReady{};
        if (!ReadExactLocked(&bufferReady, sizeof(bufferReady), kControlTimeoutMs, shouldCancel, ioOutcome, outDiagnostics.error)) {
            ResetWorkerLocked();
            if (ioOutcome == TransportOutcome::Cancelled) outStatus = RestoreSdkRunStatus::Cancelled;
            return ioOutcome;
        }
        if (ValidateLease(bufferReady.lease) != ErrorCode::None ||
            bufferReady.lease.handleType != HandleType::Win32FileMapping ||
            bufferReady.lease.byteSize < totalBytes64 || !process_) {
            ResetWorkerLocked();
            outDiagnostics.error = "Restore worker: invalid shared buffer lease";
            return TransportOutcome::TransportFailed;
        }

        HANDLE workerHandle = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(bufferReady.lease.handleValue));
        if (workerHandle == nullptr || workerHandle == INVALID_HANDLE_VALUE) {
            ResetWorkerLocked();
            outDiagnostics.error = "Restore worker: invalid buffer handle";
            return TransportOutcome::TransportFailed;
        }
        ++resourceTransferAttempts_;
        HANDLE localHandle = nullptr;
        if (!DuplicateHandle(
                process_.Get(), workerHandle, GetCurrentProcess(), &localHandle,
                0u, FALSE, DUPLICATE_SAME_ACCESS) || !localHandle) {
            ResetWorkerLocked();
            outDiagnostics.error = "Restore worker: failed to pull shared buffer handle";
            return TransportOutcome::TransportFailed;
        }
        CpuSharedSurface surface = CpuSharedSurface::OpenInherited(localHandle, bufferReady.lease.byteSize);
        if (!surface.IsValid()) {
            CloseHandle(localHandle);
            ResetWorkerLocked();
            outDiagnostics.error = "Restore worker: failed to map shared buffer";
            return TransportOutcome::TransportFailed;
        }

        auto* base = static_cast<std::uint8_t*>(surface.Data());
        for (std::uint32_t y = 0u; y < height; ++y) {
            std::memcpy(
                base + static_cast<std::size_t>(y) * tightStride,
                inputBgr8 + static_cast<std::size_t>(y) * inputStrideBytes,
                static_cast<std::size_t>(tightStride));
        }

        // Step 2: Execute Restore out-of-process on the prepared slice.
        const RequestId execReqId = NextRequestIdLocked();
        ExecuteRestorePayload execPayload{};
        execPayload.resourceId = bufferReady.lease.resourceId;
        execPayload.leaseId = bufferReady.lease.leaseId;
        execPayload.width = width;
        execPayload.height = height;
        execPayload.strideBytes = static_cast<std::uint32_t>(tightStride);
        execPayload.inputOffset = 0u;
        execPayload.outputOffset = static_cast<std::uint32_t>(frameBytes64);

        MessageHeader execHdr{};
        execHdr.version = kRestoreProtocolVersion;
        execHdr.type = WireType(MessageType::ExecuteRestore);
        execHdr.payloadSize = sizeof(execPayload);
        execHdr.requestId = execReqId;

        if (!WriteExactLocked(&execHdr, sizeof(execHdr), kControlTimeoutMs, shouldCancel, ioOutcome, outDiagnostics.error) ||
            !WriteExactLocked(&execPayload, sizeof(execPayload), kControlTimeoutMs, shouldCancel, ioOutcome, outDiagnostics.error)) {
            surface.Reset();
            ResetWorkerLocked();
            if (ioOutcome == TransportOutcome::Cancelled) outStatus = RestoreSdkRunStatus::Cancelled;
            return ioOutcome;
        }

        MessageHeader execReplyHdr{};
        if (!ReadHeaderLocked(execReqId, kExecuteTimeoutMs, shouldCancel, execReplyHdr, ioOutcome, outDiagnostics.error)) {
            surface.Reset();
            ResetWorkerLocked();
            if (ioOutcome == TransportOutcome::Cancelled) outStatus = RestoreSdkRunStatus::Cancelled;
            return ioOutcome;
        }
        if (RestoreType(execReplyHdr) != MessageType::RestoreReady ||
            execReplyHdr.payloadSize != sizeof(RestoreReadyPayload)) {
            surface.Reset();
            ResetWorkerLocked();
            outDiagnostics.error = "Restore worker: unexpected RestoreReady reply";
            return TransportOutcome::TransportFailed;
        }
        RestoreReadyPayload ready{};
        if (!ReadExactLocked(&ready, sizeof(ready), kControlTimeoutMs, shouldCancel, ioOutcome, outDiagnostics.error)) {
            surface.Reset();
            ResetWorkerLocked();
            if (ioOutcome == TransportOutcome::Cancelled) outStatus = RestoreSdkRunStatus::Cancelled;
            return ioOutcome;
        }

        outDiagnostics.totalMs = ready.totalMs;
        outDiagnostics.mode = BoundedChars(ready.mode, sizeof(ready.mode));
        outDiagnostics.repairRoute = BoundedChars(ready.repairRoute, sizeof(ready.repairRoute));
        outDiagnostics.backendUsed = BoundedChars(ready.backendUsed, sizeof(ready.backendUsed));
        outDiagnostics.deviceName = BoundedChars(ready.deviceName, sizeof(ready.deviceName));
        outDiagnostics.error = BoundedChars(ready.error, sizeof(ready.error));
        outStatus = FromWireStatus(ready.status);

        if (outStatus == RestoreSdkRunStatus::Success) {
            const std::uint8_t* srcOut = base + frameBytes64;
            for (std::uint32_t y = 0u; y < height; ++y) {
                std::memcpy(
                    outputBgr8 + static_cast<std::size_t>(y) * outputStrideBytes,
                    srcOut + static_cast<std::size_t>(y) * tightStride,
                    static_cast<std::size_t>(tightStride));
            }
        }
        surface.Reset();
        ReleaseWorkerBufferLocked(bufferReady.lease);
        return TransportOutcome::Completed;
    }
    return TransportOutcome::TransportFailed;
}

void RestoreWorkerClient::Trim() noexcept {
    std::lock_guard<std::mutex> lock(ioMutex_);
    if (!WorkerAliveLocked() || !pipe_) return;
    MessageHeader hdr{};
    hdr.version = kRestoreProtocolVersion;
    hdr.type = WireType(MessageType::Trim);
    hdr.payloadSize = 0u;
    hdr.requestId = NextRequestIdLocked();
    TransportOutcome ignoredOutcome = TransportOutcome::TransportFailed;
    std::string ignoredError;
    if (!WriteExactLocked(&hdr, sizeof(hdr), 500u, {}, ignoredOutcome, ignoredError)) {
        ResetWorkerLocked();
    }
}

void RestoreWorkerClient::Shutdown() noexcept {
    std::lock_guard<std::mutex> lock(ioMutex_);
    if (WorkerAliveLocked() && pipe_) {
        MessageHeader hdr{};
        hdr.version = kRestoreProtocolVersion;
        hdr.type = WireType(MessageType::Shutdown);
        hdr.payloadSize = 0u;
        hdr.requestId = NextRequestIdLocked();
        TransportOutcome ignoredOutcome = TransportOutcome::TransportFailed;
        std::string ignoredError;
        (void)WriteExactLocked(&hdr, sizeof(hdr), kShutdownWriteTimeoutMs, {}, ignoredOutcome, ignoredError);
    }
    ResetWorkerLocked();
}

std::uint32_t RestoreWorkerClient::WorkerProcessIdForTest() const noexcept {
    std::lock_guard<std::mutex> lock(ioMutex_);
    return WorkerAliveLocked() ? processId_ : 0u;
}

std::uint64_t RestoreWorkerClient::ResourceTransferAttemptsForTest() const noexcept {
    std::lock_guard<std::mutex> lock(ioMutex_);
    return resourceTransferAttempts_;
}

void RestoreWorkerClient::TerminateWorkerForTest() noexcept {
    std::lock_guard<std::mutex> lock(ioMutex_);
    if (process_) {
        TerminateProcess(process_.Get(), 0xC0000005u);
        WaitForSingleObject(process_.Get(), 3000u);
    }
    ResetWorkerLocked();
}

#endif  // _WIN32

}  // namespace fasticc::ipc::restoreworker
