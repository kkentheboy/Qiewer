#include "../test_hooks.h"
#include "pdf_worker_client_win.h"
#include "isolated_process_launch.h"
#include "overlapped_pipe_win.h"
#include "../file_identity.h"
#include "../diagnostics.h"

#ifdef _WIN32

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <thread>
#include <utility>

namespace fasticc::ipc::pdfworker {
namespace {

constexpr DWORD kConnectTimeoutMilliseconds = 10000u;
constexpr ULONGLONG kResponseTimeoutMilliseconds = 30000u;
constexpr DWORD kMinTestTimeoutMilliseconds = 30u;
constexpr wchar_t kPdfWorkerExportInnerSuffix[] = L".qiewer-pdf-inner-tmp";

std::int64_t PdfClientPhaseQueryPerformanceTicks() noexcept {
    LARGE_INTEGER value{};
    return QueryPerformanceCounter(&value) ? value.QuadPart : 0;
}

double PdfClientPhaseMilliseconds(std::int64_t started, std::int64_t finished) noexcept {
    if (started == 0 || finished == 0 || finished < started) return 0.0;
    static const double frequency = []() noexcept {
        LARGE_INTEGER value{};
        return QueryPerformanceFrequency(&value) && value.QuadPart > 0
            ? static_cast<double>(value.QuadPart) : 1.0;
    }();
    return static_cast<double>(finished - started) * 1000.0 / frequency;
}

bool DecodeExportIdentity(
    const ExportIdentityPayload& wire, FileIdentityRecord& identity) noexcept {
    identity = {};
    if ((wire.flags & kExportIdentityKnownFlags) == 0u ||
        (wire.flags & ~kExportIdentityKnownFlags) != 0u ||
        (wire.flags & (kExportIdentityValid | kExportIdentityStableFileId)) !=
            (kExportIdentityValid | kExportIdentityStableFileId) ||
        wire.fileIndex == 0u) {
        return false;
    }
    identity.fileSize = wire.fileSize;
    identity.fileIndex = wire.fileIndex;
    identity.changeTime = wire.changeTime;
    identity.volumeSerialNumber = wire.volumeSerialNumber;
    identity.lastWrite.dwLowDateTime = wire.lastWriteLow;
    identity.lastWrite.dwHighDateTime = wire.lastWriteHigh;
    identity.hasStableFileId = true;
    identity.hasChangeTime = (wire.flags & kExportIdentityHasChangeTime) != 0u;
    identity.valid = true;
    return true;
}

bool ControlledPdfTestHooksEnabled() noexcept {
    wchar_t value[8]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_CONTROLLED_GUI_TEST", value, static_cast<DWORD>(std::size(value)));
    return length == 1u && value[0] == L'1';
}

DWORD ResponseTimeoutMilliseconds() noexcept {
    if (!ControlledPdfTestHooksEnabled()) return static_cast<DWORD>(kResponseTimeoutMilliseconds);
    wchar_t value[16]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_PDF_TEST_RESPONSE_TIMEOUT_MS", value, static_cast<DWORD>(std::size(value)));
    if (length == 0u || length >= std::size(value)) return static_cast<DWORD>(kResponseTimeoutMilliseconds);
    wchar_t* end = nullptr;
    const unsigned long parsed = std::wcstoul(value, &end, 10);
    if (end == value || *end != L'\0' || parsed < kMinTestTimeoutMilliseconds ||
        parsed > kResponseTimeoutMilliseconds) {
        return static_cast<DWORD>(kResponseTimeoutMilliseconds);
    }
    return static_cast<DWORD>(parsed);
}

void PreservePdfExportTemporaryDiagnostic(
    const std::wstring& outputPath, const std::wstring& envelopePath,
    std::wstring& error, bool publicationUnknown) noexcept {
    try {
        if (!error.empty()) error += L"；";
        if (publicationUnknown) {
            error += L"本页提交结果未确认，请检查最终路径：";
            error += outputPath;
            error += L"；";
        }
        error += L"PDF worker 暂存对象身份未确认，暂存路径已保留（如存在）：";
        error += envelopePath;
        error += L"；";
        error += envelopePath + kPdfWorkerExportInnerSuffix;
    } catch (...) {
    }
}

std::wstring WorkerPath() {
    if (ControlledPdfTestHooksEnabled()) {
        wchar_t missingHook[8]{};
        const DWORD hookLength = ::qiewer::test_hooks::ReadEnvironmentVariable(
            L"QIEWER_PDF_TEST_FORCE_WORKER_MISSING", missingHook,
            static_cast<DWORD>(std::size(missingHook)));
        if (hookLength == 1u && missingHook[0] == L'1') return {};
    }
    std::wstring buffer(32768u, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0u || length >= buffer.size()) return {};
    buffer.resize(length);
    std::filesystem::path path(buffer);
    path.replace_filename(L"QiewerPdfWorker.exe");
    return path.wstring();
}

bool IsBrokenPipeError(DWORD value) noexcept {
    return value == ERROR_BROKEN_PIPE || value == ERROR_PIPE_NOT_CONNECTED ||
           value == ERROR_NO_DATA || value == ERROR_INVALID_HANDLE;
}

template <typename T>
bool ReadPod(const std::byte*& cursor, const std::byte* end, T& out) noexcept {
    if (cursor > end || static_cast<std::size_t>(end - cursor) < sizeof(T)) return false;
    std::memcpy(&out, cursor, sizeof(T));
    cursor += sizeof(T);
    return true;
}

bool ReadSerializedStrings(
    const void* data, std::uint64_t byteSize, std::uint32_t expectedCount,
    std::vector<std::wstring>& strings) {
    strings.clear();
    if (expectedCount == 0u) return byteSize == 0u;
    if (!data || byteSize > static_cast<std::uint64_t>(SIZE_MAX)) return false;
    const auto* cursor = static_cast<const std::byte*>(data);
    const auto* end = cursor + static_cast<std::size_t>(byteSize);
    strings.reserve(expectedCount);
    for (std::uint32_t i = 0; i < expectedCount; ++i) {
        std::uint32_t chars = 0u;
        if (!ReadPod(cursor, end, chars) || chars > 8u * 1024u * 1024u) return false;
        const std::uint64_t bytes64 = static_cast<std::uint64_t>(chars) * sizeof(wchar_t);
        if (bytes64 > static_cast<std::uint64_t>(end - cursor)) return false;
        const wchar_t* text = reinterpret_cast<const wchar_t*>(cursor);
        strings.emplace_back(text, text + chars);
        cursor += static_cast<std::size_t>(bytes64);
    }
    return cursor == end;
}

std::function<bool()> MakeCancelFn(const PdfCancellationProbe& probe) {
    if (!probe) return {};
    return [probe]() { return probe(); };
}

} // namespace

PdfWorkerClient& PdfWorkerClient::Shared() noexcept {
    static PdfWorkerClient instance;
    return instance;
}

PdfWorkerClient::~PdfWorkerClient() {
    Shutdown();
}

bool PdfWorkerClient::DisabledByEnvironment() const noexcept {
    wchar_t value[8]{};
    const DWORD count = ::qiewer::test_hooks::ReadEnvironmentVariable(L"QIEWER_PDF_WORKER", value, static_cast<DWORD>(std::size(value)));
    return count > 0u && count < std::size(value) && value[0] == L'0' && value[1] == L'\0';
}

bool PdfWorkerClient::WorkerAliveLocked(const WorkerChannel& channel) const noexcept {
    if (!channel.process_ || !channel.pipe_) return false;
    return WaitForSingleObject(channel.process_.Get(), 0u) == WAIT_TIMEOUT;
}

void PdfWorkerClient::ResetWorkerLocked(WorkerChannel& channel) noexcept {
    for (auto& slot : channel.ringSlots_) {
        slot.generation = 0u;
        slot.surface.Reset();
    }
    channel.pipe_.Reset();
    channel.job_.Reset();
    if (channel.process_) (void)WaitForSingleObject(channel.process_.Get(), 1000u);
    channel.process_.Reset();
    channel.processId_ = 0u;
}

void PdfWorkerClient::ShutdownChannelLocked(WorkerChannel& channel) noexcept {
    if (WorkerAliveLocked(channel) && channel.pipe_) {
        std::wstring ignored;
        const RequestId id = NextRequestIdLocked(channel);
        if (SendHeaderLocked(channel, MessageType::Shutdown, 0u, 0u, id, ignored)) {
            (void)ReadResultLocked(channel, id, 0u, {}, ignored);
        }
    }
    ResetWorkerLocked(channel);
}

void PdfWorkerClient::AppendWorkerExitDiagnosticLocked(
    const WorkerChannel& channel, std::wstring& error) const {
    if (!channel.process_) return;
    DWORD code = STILL_ACTIVE;
    if (GetExitCodeProcess(channel.process_.Get(), &code) && code != STILL_ACTIVE) {
        error += L" (worker exit=" + std::to_wstring(code) + L")";
    }
}

bool PdfWorkerClient::LaunchWorkerLocked(
    WorkerChannel& channel, std::wstring& error, const PdfCancellationProbe& probe) {
    const std::wstring workerPath = WorkerPath();
    if (workerPath.empty() || GetFileAttributesW(workerPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        error = L"PDF worker executable is unavailable.";
        return false;
    }

    const std::wstring pipeName = fasticc::ipc::pipe::MakeUniquePipeName(channel.role);
    UniqueWinHandle serverPipe;
    DWORD pipeErr = ERROR_SUCCESS;
    if (!fasticc::ipc::pipe::CreateServerPipe(pipeName, serverPipe, 65536u, &pipeErr)) {
        error = L"PDF worker: failed to create overlapped named pipe (" + std::to_wstring(pipeErr) + L").";
        return false;
    }

    UniqueWinHandle connectEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!connectEvent) {
        error = L"PDF worker: failed to create pipe connect event.";
        return false;
    }
    OVERLAPPED connectOv{};
    connectOv.hEvent = connectEvent.Get();
    bool connectPending = false;
    if (!fasticc::ipc::pipe::StartServerConnect(serverPipe.Get(), connectOv, connectPending, &pipeErr)) {
        error = L"PDF worker: ConnectNamedPipe failed (" + std::to_wstring(pipeErr) + L").";
        return false;
    }

    fasticc::ipc::BoundedProcessLaunchOptions launchOptions{};
    launchOptions.applicationPath = workerPath.c_str();
    launchOptions.commandLine = L"\"" + workerPath + L"\" --qiewer-pdf-worker --pipe \"" + pipeName + L"\"";
    launchOptions.inheritedHandles = nullptr;
    launchOptions.inheritedHandleCount = 0u;
    launchOptions.priorityClass = NORMAL_PRIORITY_CLASS;
    launchOptions.enableEcoQos = false;
    launchOptions.jobLimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    launchOptions.activeProcessLimit = 1u;
    launchOptions.processMemoryLimitBytes = fasticc::ipc::kPdfWorkerMemoryLimitBytes;
    launchOptions.requireJobObject = true;

    fasticc::ipc::BoundedProcessHandles launched{};
    DWORD launchError = ERROR_SUCCESS;
    if (!fasticc::ipc::LaunchBoundedChildProcess(launchOptions, launched, &launchError)) {
        if (connectPending) fasticc::ipc::pipe::CancelAndDrainOverlapped(serverPipe.Get(), connectOv);
        error = L"PDF worker: CreateProcess/Job launch failed (" + std::to_wstring(launchError) + L").";
        return false;
    }
    UniqueWinHandle process(launched.process);
    UniqueWinHandle thread(launched.thread);
    UniqueWinHandle job(launched.job);

    if (connectPending) {
        DWORD waitErr = ERROR_SUCCESS;
        const auto status = fasticc::ipc::pipe::WaitServerConnect(
            serverPipe.Get(), connectOv, kConnectTimeoutMilliseconds,
            process.Get(), nullptr, MakeCancelFn(probe), &waitErr);
        if (status != fasticc::ipc::pipe::IoStatus::Ok) {
            job.Reset();
            (void)WaitForSingleObject(process.Get(), 500u);
            error = status == fasticc::ipc::pipe::IoStatus::Cancelled
                ? L"已取消"
                : L"PDF worker: pipe connect failed (" + std::to_wstring(waitErr) + L").";
            return false;
        }
    }

    channel.pipe_ = std::move(serverPipe);
    channel.process_ = std::move(process);
    channel.job_ = std::move(job);
    channel.processId_ = launched.processId;
    return true;
}

CallStatus PdfWorkerClient::EnsureWorkerLocked(
    WorkerChannel& channel, std::wstring& error, const PdfCancellationProbe& probe) {
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (DisabledByEnvironment()) {
        error = L"PDF worker is disabled.";
        return CallStatus::Disabled;
    }
    if (WorkerAliveLocked(channel)) return CallStatus::Success;
    ResetWorkerLocked(channel);
    if (!LaunchWorkerLocked(channel, error, probe)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::WorkerUnavailable;
    }
    if (probe && probe()) {
        error = L"已取消";
        ResetWorkerLocked(channel);
        return CallStatus::Cancelled;
    }
    const std::uint64_t quota = desiredCacheQuota_.load(std::memory_order_acquire);
    if (quota == kDefaultRenderCacheQuota) return CallStatus::Success;

    CacheQuotaPayload payload{};
    payload.bytes = quota;
    const RequestId id = NextRequestIdLocked(channel);
    if (!SendHeaderLocked(channel, MessageType::SetCacheQuota, 0u, sizeof(payload), id, error, probe) ||
        !WriteExact(channel, &payload, sizeof(payload), error, probe) ||
        ReadResultLocked(channel, id, 0u, probe, error) != CallStatus::Success) {
        const bool cancelled = error == L"已取消";
        ResetWorkerLocked(channel);
        return cancelled ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    return CallStatus::Success;
}

bool PdfWorkerClient::WriteExact(
    WorkerChannel& channel, const void* data, DWORD bytes, std::wstring& error,
    const PdfCancellationProbe& probe) {
    if (!channel.pipe_) {
        error = L"PDF worker pipe is broken.";
        return false;
    }
    DWORD code = ERROR_SUCCESS;
    const auto status = fasticc::ipc::pipe::WriteExactOverlapped(
        channel.pipe_.Get(), data, bytes, ResponseTimeoutMilliseconds(),
        channel.process_.Get(), nullptr, MakeCancelFn(probe), &code);
    if (status == fasticc::ipc::pipe::IoStatus::Ok) return true;
    if (status == fasticc::ipc::pipe::IoStatus::Cancelled) {
        error = L"已取消";
    } else if (status == fasticc::ipc::pipe::IoStatus::Timeout) {
        if (channel.process_) TerminateProcess(channel.process_.Get(), 0xE1F0u);
        error = L"PDF worker response timed out.";
        ResetWorkerLocked(channel);
    } else if (status == fasticc::ipc::pipe::IoStatus::PeerExited) {
        error = L"PDF worker exited before replying.";
    } else {
        error = IsBrokenPipeError(code) ? L"PDF worker pipe is broken." : L"PDF worker write failed.";
    }
    return false;
}

bool PdfWorkerClient::ReadExact(
    WorkerChannel& channel, void* data, DWORD bytes, const PdfCancellationProbe& probe, std::wstring& error) {
    if (!channel.pipe_) {
        error = L"PDF worker pipe is broken.";
        return false;
    }
    DWORD code = ERROR_SUCCESS;
    const auto status = fasticc::ipc::pipe::ReadExactOverlapped(
        channel.pipe_.Get(), data, bytes, ResponseTimeoutMilliseconds(),
        channel.process_.Get(), nullptr, MakeCancelFn(probe), &code);
    if (status == fasticc::ipc::pipe::IoStatus::Ok) return true;
    if (status == fasticc::ipc::pipe::IoStatus::Cancelled) {
        if (channel.process_) TerminateProcess(channel.process_.Get(), 0xE1CAu);
        error = L"已取消";
        ResetWorkerLocked(channel);
        return false;
    }
    if (status == fasticc::ipc::pipe::IoStatus::Timeout) {
        if (channel.process_) TerminateProcess(channel.process_.Get(), 0xE1F0u);
        error = L"PDF worker response timed out.";
        ResetWorkerLocked(channel);
        return false;
    }
    if (status == fasticc::ipc::pipe::IoStatus::PeerExited) {
        error = L"PDF worker exited before replying.";
        return false;
    }
    error = IsBrokenPipeError(code) ? L"PDF worker pipe is broken." : L"PDF worker read failed.";
    return false;
}

RequestId PdfWorkerClient::NextRequestIdLocked(WorkerChannel& channel) noexcept {
    ++channel.requestId_;
    if (channel.requestId_ == 0u) ++channel.requestId_;
    return channel.requestId_;
}

bool PdfWorkerClient::SendHeaderLocked(
    WorkerChannel& channel, MessageType type, std::uint64_t generation, std::uint32_t payloadSize,
    RequestId requestId, std::wstring& error, const PdfCancellationProbe& probe) {
    fasticc::ipc::MessageHeader header{};
    header.version = kPdfProtocolVersion;
    header.type = WireType(type);
    header.payloadSize = payloadSize;
    header.requestId = requestId;
    header.generation = fasticc::GenerationTag(generation);
    return WriteExact(channel, &header, sizeof(header), error, probe);
}

template <typename Payload>
bool PdfWorkerClient::SendPathLocked(
    WorkerChannel& channel, MessageType type, std::uint64_t generation, const Payload& payload,
    const std::wstring& path, RequestId requestId, std::wstring& error,
    const PdfCancellationProbe& probe) {
    const std::uint64_t pathBytes64 = static_cast<std::uint64_t>(path.size()) * sizeof(wchar_t);
    const std::uint64_t total64 = sizeof(Payload) + pathBytes64;
    if (path.empty() || path.size() > kMaxPathChars || total64 > kMaxControlPayloadBytes) {
        error = L"PDF worker: invalid path payload.";
        return false;
    }
    if (!SendHeaderLocked(channel, type, generation, static_cast<std::uint32_t>(total64), requestId, error, probe) ||
        !WriteExact(channel, &payload, sizeof(payload), error, probe)) {
        return false;
    }
    return WriteExact(channel, path.data(), static_cast<DWORD>(pathBytes64), error, probe);
}

bool PdfWorkerClient::ReadHeader(
    WorkerChannel& channel, fasticc::ipc::MessageHeader& header, std::uint64_t generation,
    const PdfCancellationProbe& probe, std::wstring& error) {
    if (!ReadExact(channel, &header, sizeof(header), probe, error)) return false;
    if (pdfworker::ValidateHeader(header) != ErrorCode::None || header.generation.Value() != generation) {
        error = L"PDF worker returned an invalid or stale envelope.";
        return false;
    }
    return true;
}

bool PdfWorkerClient::AdoptResourceLocked(
    WorkerChannel& channel, const fasticc::ipc::MessageHeader& header, const ResourceLease& lease,
    CpuSharedSurface& surface, std::wstring& error) {
    surface.Reset();
    if (header.resourceId == 0u || lease.resourceId != header.resourceId ||
        ValidateLease(lease) != ErrorCode::None ||
        lease.handleType != HandleType::Win32FileMapping ||
        lease.handleValue == 0u ||
        lease.handleValue == static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(INVALID_HANDLE_VALUE))) {
        error = L"PDF worker returned an invalid resource lease.";
        return false;
    }
    if (!channel.process_) {
        error = L"PDF worker process is unavailable for resource transfer.";
        return false;
    }

    const HANDLE source = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(lease.handleValue));
    HANDLE localRaw = nullptr;
    resourceTransferAttempts_.fetch_add(1u, std::memory_order_relaxed);
    if (!DuplicateHandle(
            channel.process_.Get(), source, GetCurrentProcess(), &localRaw,
            0u, FALSE, DUPLICATE_SAME_ACCESS) || localRaw == nullptr) {
        error = L"PDF worker resource handle could not be duplicated.";
        return false;
    }
    UniqueWinHandle local(localRaw);
    surface = CpuSharedSurface::OpenInherited(local.Get(), lease.byteSize);
    if (!surface.IsValid()) {
        error = L"PDF worker shared resource could not be opened.";
        return false;
    }
    (void)local.Release();
    return true;
}

bool PdfWorkerClient::ReadSurfacePixelsLocked(
    WorkerChannel& channel,
    const fasticc::ipc::MessageHeader& header,
    const SurfaceReadyPayload& result,
    std::uint32_t pageIndex,
    std::shared_ptr<DecodedImage>& out,
    std::wstring& error) {
    out.reset();
    const std::uint64_t expectedStride = static_cast<std::uint64_t>(result.width) * 4u;
    const std::uint64_t expectedBytes = static_cast<std::uint64_t>(result.rowStrideBytes) * result.height;
    if (result.width == 0u || result.height == 0u ||
        expectedStride > std::numeric_limits<std::uint32_t>::max() ||
        result.rowStrideBytes != static_cast<std::uint32_t>(expectedStride) ||
        expectedBytes == 0u ||
        result.ringSlotIndex >= kPdfRingSlotCount ||
        result.ringSlotGeneration == 0u ||
        result.lease.byteSize < expectedBytes ||
        result.lease.handleType != HandleType::Win32FileMapping ||
        result.lease.handleValue == 0u || result.lease.resourceId != header.resourceId ||
        ValidateLease(result.lease) != ErrorCode::None) {
        error = L"PDF worker returned an invalid shared surface descriptor.";
        return false;
    }

    auto& slot = channel.ringSlots_[result.ringSlotIndex];
    const bool needsMap =
        ((result.ringFlags & kSurfaceFlagRingNewMapping) != 0u) ||
        !slot.surface.IsValid() ||
        slot.generation != result.ringSlotGeneration ||
        slot.surface.ByteSize() < expectedBytes;

    const bool trace = fasticc::VerboseDiagnosticsEnabled();
    if (needsMap) {
        const std::int64_t mappingStarted = trace ? PdfClientPhaseQueryPerformanceTicks() : 0;
        CpuSharedSurface fresh;
        if (!AdoptResourceLocked(channel, header, result.lease, fresh, error)) {
            if (trace) {
                const double mappingMs = PdfClientPhaseMilliseconds(mappingStarted, PdfClientPhaseQueryPerformanceTicks());
                fasticc::AppendDiagnosticLogVerbose(L"PDF_PHASE",
                    L"phase=client_mapping pageZero=" + std::to_wstring(pageIndex) +
                    L" width=" + std::to_wstring(result.width) +
                    L" height=" + std::to_wstring(result.height) +
                    L" bytes=" + std::to_wstring(result.lease.byteSize) +
                    L" mappingMs=" + std::to_wstring(mappingMs) + L" ok=0");
            }
            return false;
        }
        slot.surface = std::move(fresh);
        slot.generation = result.ringSlotGeneration;
        if (trace) {
            const double mappingMs = PdfClientPhaseMilliseconds(mappingStarted, PdfClientPhaseQueryPerformanceTicks());
            fasticc::AppendDiagnosticLogVerbose(L"PDF_PHASE",
                L"phase=client_mapping pageZero=" + std::to_wstring(pageIndex) +
                L" width=" + std::to_wstring(result.width) +
                L" height=" + std::to_wstring(result.height) +
                L" bytes=" + std::to_wstring(result.lease.byteSize) +
                L" mappingMs=" + std::to_wstring(mappingMs) + L" ringNew=1 ok=1");
        }
    }

    if (!slot.surface.IsValid() || slot.surface.ByteSize() < expectedBytes) {
        error = L"PDF worker ring slot mapping is invalid.";
        return false;
    }

    auto decoded = std::make_shared<DecodedImage>();
    decoded->width = result.width;
    decoded->height = result.height;
    decoded->sourceWidth = result.width;
    decoded->sourceHeight = result.height;
    decoded->maximumDecodedEdge = std::max(result.width, result.height);
    decoded->displayProxy = true;
    const std::int64_t hostCopyStarted = trace ? PdfClientPhaseQueryPerformanceTicks() : 0;
    decoded->srgbPixels.resize(static_cast<std::size_t>(expectedBytes));
    std::memcpy(decoded->srgbPixels.data(), slot.surface.Data(), decoded->srgbPixels.size());
    const std::int64_t hostCopyDone = trace ? PdfClientPhaseQueryPerformanceTicks() : 0;
    if (trace) {
        const double hostCopyMs = PdfClientPhaseMilliseconds(hostCopyStarted, hostCopyDone);
        fasticc::AppendDiagnosticLogVerbose(L"PDF_PHASE",
            L"phase=client_hostcopy pageZero=" + std::to_wstring(pageIndex) +
            L" width=" + std::to_wstring(result.width) +
            L" height=" + std::to_wstring(result.height) +
            L" bytes=" + std::to_wstring(expectedBytes) +
            L" hostCopyMs=" + std::to_wstring(hostCopyMs) + L" ok=1");
    }
    out = std::move(decoded);
    return true;
}

bool PdfWorkerClient::ReleaseResourceLocked(
    WorkerChannel& channel, const ResourceLease& lease, std::wstring& error) {
    if (lease.resourceId == 0u || lease.leaseId == 0u) return false;
    ResourceReleasePayload payload{};
    payload.resourceId = lease.resourceId;
    payload.leaseId = lease.leaseId;

    fasticc::ipc::MessageHeader header{};
    header.version = kPdfProtocolVersion;
    header.type = WireType(MessageType::ReleaseResource);
    header.payloadSize = sizeof(payload);
    header.requestId = NextRequestIdLocked(channel);
    header.resourceId = lease.resourceId;
    if (!WriteExact(channel, &header, sizeof(header), error) ||
        !WriteExact(channel, &payload, sizeof(payload), error)) {
        return false;
    }
    return ReadResultLocked(channel, header.requestId, 0u, {}, error) == CallStatus::Success;
}

CallStatus PdfWorkerClient::ReadErrorLocked(
    WorkerChannel& channel, const fasticc::ipc::MessageHeader& header,
    const PdfCancellationProbe& probe, std::wstring& error) {
    if (header.payloadSize < sizeof(ResultPayload)) {
        error = L"PDF worker returned a truncated error.";
        return CallStatus::TransportFailed;
    }
    ResultPayload payload{};
    if (!ReadExact(channel, &payload, sizeof(payload), probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    const std::uint64_t messageBytes64 =
        static_cast<std::uint64_t>(payload.messageChars) * sizeof(wchar_t);
    if (payload.messageChars > kMaxErrorChars ||
        sizeof(payload) + messageBytes64 != header.payloadSize) {
        error = L"PDF worker returned an invalid error payload.";
        return CallStatus::TransportFailed;
    }
    std::wstring message(payload.messageChars, L'\0');
    if (!message.empty() &&
        !ReadExact(channel, message.data(), static_cast<DWORD>(messageBytes64), probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    error = message.empty() ? L"PDF worker request failed." : std::move(message);
    return payload.status == Status::Cancelled ? CallStatus::Cancelled : CallStatus::OperationFailed;
}

CallStatus PdfWorkerClient::ReadResultLocked(
    WorkerChannel& channel, RequestId requestId, std::uint64_t generation,
    const PdfCancellationProbe& probe, std::wstring& error) {
    fasticc::ipc::MessageHeader header{};
    if (!ReadHeader(channel, header, generation, probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (header.requestId != requestId) {
        error = L"PDF worker returned a mismatched request id.";
        return CallStatus::TransportFailed;
    }
    if (PdfType(header) == MessageType::Error) return ReadErrorLocked(channel, header, probe, error);
    if (PdfType(header) != MessageType::Result || header.payloadSize != 0u) {
        error = L"PDF worker returned an unexpected result.";
        return CallStatus::TransportFailed;
    }
    return CallStatus::Success;
}

CallStatus PdfWorkerClient::ReadExportResultLocked(
    WorkerChannel& channel, RequestId requestId, std::uint64_t generation,
    const PdfCancellationProbe& probe, std::wstring& error,
    FileIdentityRecord& committedIdentity) {
    committedIdentity = {};
    fasticc::ipc::MessageHeader header{};
    if (!ReadHeader(channel, header, generation, probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (header.requestId != requestId) {
        error = L"PDF worker returned a mismatched request id.";
        return CallStatus::TransportFailed;
    }
    if (PdfType(header) == MessageType::Error) return ReadErrorLocked(channel, header, probe, error);
    if (PdfType(header) != MessageType::ExportResult ||
        header.payloadSize != sizeof(ExportResultPayload)) {
        error = L"PDF worker returned an invalid export result payload.";
        return CallStatus::TransportFailed;
    }
    ExportResultPayload payload{};
    if (!ReadExact(channel, &payload, sizeof(payload), probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (!DecodeExportIdentity(payload.committedIdentity, committedIdentity)) {
        error = L"PDF worker returned an invalid committed export identity.";
        committedIdentity = {};
        return CallStatus::TransportFailed;
    }
    return CallStatus::Success;
}

bool PdfWorkerClient::RetryableTransportFailureLocked(
    CallStatus status, const std::wstring&) const noexcept {
    return status == CallStatus::TransportFailed;
}

CallStatus PdfWorkerClient::OpenLocked(
    WorkerChannel& channel, const std::wstring& path, std::uint32_t& pageCount,
    std::wstring& error, const PdfCancellationProbe& probe, std::uint64_t generation) {
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (const CallStatus ensureStatus = EnsureWorkerLocked(channel, error, probe);
        ensureStatus != CallStatus::Success) {
        return ensureStatus;
    }
    PathPayload payload{};
    payload.pathChars = static_cast<std::uint32_t>(path.size());
    const RequestId id = NextRequestIdLocked(channel);
    if (!SendPathLocked(channel, MessageType::Open, generation, payload, path, id, error, probe)) {
        const bool cancelled = error == L"已取消";
        ResetWorkerLocked(channel);
        return cancelled ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    fasticc::ipc::MessageHeader header{};
    if (!ReadHeader(channel, header, generation, probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (header.requestId != id) return CallStatus::TransportFailed;
    if (PdfType(header) == MessageType::Error) return ReadErrorLocked(channel, header, probe, error);
    if (PdfType(header) != MessageType::OpenResult || header.payloadSize != sizeof(OpenResultPayload)) {
        error = L"PDF worker returned an invalid open result.";
        return CallStatus::TransportFailed;
    }
    OpenResultPayload result{};
    if (!ReadExact(channel, &result, sizeof(result), probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (result.pageCount == 0u) {
        error = L"PDF worker returned zero pages.";
        return CallStatus::OperationFailed;
    }
    pageCount = result.pageCount;
    return CallStatus::Success;
}

CallStatus PdfWorkerClient::PageDescriptorLocked(
    WorkerChannel& channel, const std::wstring& path, std::uint32_t pageIndex,
    PdfPageDescriptor& descriptor, std::wstring& error,
    const PdfCancellationProbe& probe, std::uint64_t generation) {
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (const CallStatus ensureStatus = EnsureWorkerLocked(channel, error, probe);
        ensureStatus != CallStatus::Success) {
        return ensureStatus;
    }
    PagePayload payload{};
    payload.pageIndex = pageIndex;
    payload.pathChars = static_cast<std::uint32_t>(path.size());
    const RequestId id = NextRequestIdLocked(channel);
    if (!SendPathLocked(channel, MessageType::PageDescriptor, generation, payload, path, id, error, probe)) {
        const bool cancelled = error == L"已取消";
        ResetWorkerLocked(channel);
        return cancelled ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    fasticc::ipc::MessageHeader header{};
    if (!ReadHeader(channel, header, generation, probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (header.requestId != id) return CallStatus::TransportFailed;
    if (PdfType(header) == MessageType::Error) return ReadErrorLocked(channel, header, probe, error);
    if (PdfType(header) != MessageType::DescriptorResult ||
        header.payloadSize != sizeof(DescriptorResultPayload)) {
        error = L"PDF worker returned an invalid page descriptor.";
        return CallStatus::TransportFailed;
    }
    DescriptorResultPayload result{};
    if (!ReadExact(channel, &result, sizeof(result), probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    descriptor.widthDip = result.widthDip;
    descriptor.heightDip = result.heightDip;
    return descriptor.Valid() ? CallStatus::Success : CallStatus::OperationFailed;
}

CallStatus PdfWorkerClient::RenderPreviewLocked(
    WorkerChannel& channel, const std::wstring& path, std::uint32_t pageIndex,
    std::uint32_t maximumEdge, std::shared_ptr<DecodedImage>& image, std::wstring& error,
    const PdfCancellationProbe& probe, std::uint64_t generation) {
    image.reset();
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (const CallStatus ensureStatus = EnsureWorkerLocked(channel, error, probe);
        ensureStatus != CallStatus::Success) {
        return ensureStatus;
    }
    PagePayload payload{};
    payload.pageIndex = pageIndex;
    payload.value = maximumEdge;
    payload.pathChars = static_cast<std::uint32_t>(path.size());
    const RequestId id = NextRequestIdLocked(channel);
    const bool trace = fasticc::VerboseDiagnosticsEnabled();
    const std::int64_t requestStarted = trace ? PdfClientPhaseQueryPerformanceTicks() : 0;
    const bool requestSent = SendPathLocked(
        channel, MessageType::RenderPreview, generation, payload, path, id, error, probe);
    const std::int64_t requestDone = trace ? PdfClientPhaseQueryPerformanceTicks() : 0;
    if (!requestSent) {
        if (trace) {
            const double requestRoundtripMs = PdfClientPhaseMilliseconds(requestStarted, requestDone);
            fasticc::AppendDiagnosticLogVerbose(L"PDF_PHASE",
                L"phase=client_roundtrip pageZero=" + std::to_wstring(pageIndex) +
                L" width=0 height=0 bytes=0 requestRoundtripMs=" +
                std::to_wstring(requestRoundtripMs) + L" ok=0");
        }
        const bool cancelled = error == L"已取消";
        ResetWorkerLocked(channel);
        return cancelled ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    fasticc::ipc::MessageHeader header{};
    const bool headerRead = ReadHeader(channel, header, generation, probe, error);
    const std::int64_t headerDone = trace ? PdfClientPhaseQueryPerformanceTicks() : 0;
    if (!headerRead) {
        if (trace) {
            const double requestRoundtripMs = PdfClientPhaseMilliseconds(requestStarted, headerDone);
            fasticc::AppendDiagnosticLogVerbose(L"PDF_PHASE",
                L"phase=client_roundtrip pageZero=" + std::to_wstring(pageIndex) +
                L" width=0 height=0 bytes=0 requestRoundtripMs=" +
                std::to_wstring(requestRoundtripMs) + L" ok=0");
        }
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (header.requestId != id) return CallStatus::TransportFailed;
    if (PdfType(header) == MessageType::Error) return ReadErrorLocked(channel, header, probe, error);
    if (PdfType(header) != MessageType::SurfaceReady ||
        header.payloadSize != sizeof(SurfaceReadyPayload)) {
        error = L"PDF worker returned an invalid surface.";
        return CallStatus::TransportFailed;
    }
    SurfaceReadyPayload result{};
    const bool payloadRead = ReadExact(channel, &result, sizeof(result), probe, error);
    const std::int64_t responseDone = trace ? PdfClientPhaseQueryPerformanceTicks() : 0;
    if (!payloadRead) {
        if (trace) {
            const double requestRoundtripMs = PdfClientPhaseMilliseconds(requestStarted, responseDone);
            fasticc::AppendDiagnosticLogVerbose(L"PDF_PHASE",
                L"phase=client_roundtrip pageZero=" + std::to_wstring(pageIndex) +
                L" width=0 height=0 bytes=0 requestRoundtripMs=" +
                std::to_wstring(requestRoundtripMs) + L" ok=0");
        }
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (trace) {
        const double requestRoundtripMs = PdfClientPhaseMilliseconds(requestStarted, responseDone);
        fasticc::AppendDiagnosticLogVerbose(L"PDF_PHASE",
            L"phase=client_roundtrip pageZero=" + std::to_wstring(pageIndex) +
            L" width=" + std::to_wstring(result.width) +
            L" height=" + std::to_wstring(result.height) +
            L" bytes=" + std::to_wstring(result.lease.byteSize) +
            L" requestRoundtripMs=" + std::to_wstring(requestRoundtripMs) + L" ok=1");
    }
    if (!ReadSurfacePixelsLocked(channel, header, result, pageIndex, image, error)) {
        ResetWorkerLocked(channel);
        return CallStatus::TransportFailed;
    }
    return CallStatus::Success;
}

CallStatus PdfWorkerClient::RenderPreviewRegionLocked(
    WorkerChannel& channel, const std::wstring& path, std::uint32_t pageIndex,
    const PdfPageRegionSpec& region, std::shared_ptr<DecodedImage>& image, std::wstring& error,
    const PdfCancellationProbe& probe, std::uint64_t generation) {
    image.reset();
    if (!region.Valid()) {
        error = L"PDF 局部渲染区域无效";
        return CallStatus::OperationFailed;
    }
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (const CallStatus ensureStatus = EnsureWorkerLocked(channel, error, probe);
        ensureStatus != CallStatus::Success) {
        return ensureStatus;
    }
    RenderRegionPayload payload{};
    payload.pageIndex = pageIndex;
    payload.targetWidth = region.targetWidth;
    payload.targetHeight = region.targetHeight;
    payload.pathChars = static_cast<std::uint32_t>(path.size());
    payload.sourceX = region.sourceX;
    payload.sourceY = region.sourceY;
    payload.sourceW = region.sourceW;
    payload.sourceH = region.sourceH;
    const RequestId id = NextRequestIdLocked(channel);
    const bool requestSent = SendPathLocked(
        channel, MessageType::RenderPreviewRegion, generation, payload, path, id, error, probe);
    if (!requestSent) {
        const bool cancelled = error == L"已取消";
        ResetWorkerLocked(channel);
        return cancelled ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    fasticc::ipc::MessageHeader header{};
    if (!ReadHeader(channel, header, generation, probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (header.requestId != id) return CallStatus::TransportFailed;
    if (PdfType(header) == MessageType::Error) return ReadErrorLocked(channel, header, probe, error);
    if (PdfType(header) != MessageType::SurfaceReady ||
        header.payloadSize != sizeof(SurfaceReadyPayload)) {
        error = L"PDF worker returned an invalid region surface.";
        return CallStatus::TransportFailed;
    }
    SurfaceReadyPayload result{};
    if (!ReadExact(channel, &result, sizeof(result), probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (!ReadSurfacePixelsLocked(channel, header, result, pageIndex, image, error)) {
        ResetWorkerLocked(channel);
        return CallStatus::TransportFailed;
    }
    return CallStatus::Success;
}

CallStatus PdfWorkerClient::RenderPreviewBatchChunkLocked(
    WorkerChannel& channel,
    const std::wstring& path,
    const std::uint32_t* pageIndices,
    std::uint32_t pageCount,
    std::uint32_t maximumEdge,
    std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
    std::vector<std::pair<std::uint32_t, PdfPageDescriptor>>* descriptors,
    std::wstring& error,
    const PdfCancellationProbe& probe,
    std::uint64_t generation) {
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (const CallStatus ensureStatus = EnsureWorkerLocked(channel, error, probe);
        ensureStatus != CallStatus::Success) {
        return ensureStatus;
    }
    const std::uint64_t pathBytes64 = static_cast<std::uint64_t>(path.size()) * sizeof(wchar_t);
    const std::uint64_t indexBytes64 = static_cast<std::uint64_t>(pageCount) * sizeof(std::uint32_t);
    const std::uint64_t total64 = sizeof(BatchRenderPayload) + pathBytes64 + indexBytes64;
    if (path.empty() || path.size() > kMaxPathChars || pageCount == 0u ||
        pageCount > kPdfRingSlotCount || total64 > kMaxControlPayloadBytes) {
        error = L"PDF worker: invalid batch render payload.";
        return CallStatus::OperationFailed;
    }
    BatchRenderPayload payload{};
    payload.maximumEdge = maximumEdge;
    payload.pageCount = pageCount;
    payload.pathChars = static_cast<std::uint32_t>(path.size());
    payload.includeDescriptors = descriptors ? 1u : 0u;
    const RequestId id = NextRequestIdLocked(channel);
    if (!SendHeaderLocked(channel, MessageType::RenderPreviewBatch, generation,
                          static_cast<std::uint32_t>(total64), id, error, probe) ||
        !WriteExact(channel, &payload, sizeof(payload), error, probe) ||
        !WriteExact(channel, path.data(), static_cast<DWORD>(pathBytes64), error, probe) ||
        !WriteExact(channel, pageIndices, static_cast<DWORD>(indexBytes64), error, probe)) {
        const bool cancelled = error == L"已取消";
        ResetWorkerLocked(channel);
        return cancelled ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }

    std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>> chunkImages;
    std::vector<std::pair<std::uint32_t, PdfPageDescriptor>> chunkDescriptors;
    chunkImages.reserve(pageCount);
    if (descriptors) chunkDescriptors.reserve(pageCount);

    for (;;) {
        fasticc::ipc::MessageHeader header{};
        if (!ReadHeader(channel, header, generation, probe, error)) {
            return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
        }
        if (header.requestId != id) {
            error = L"PDF worker returned mismatched batch request id.";
            return CallStatus::TransportFailed;
        }
        const MessageType type = PdfType(header);
        if (type == MessageType::Error) {
            return ReadErrorLocked(channel, header, probe, error);
        }
        if (type == MessageType::Result && header.payloadSize == 0u) {
            break;
        }
        if (type != MessageType::BatchPageReady || header.payloadSize != sizeof(BatchPageReadyPayload)) {
            error = L"PDF worker returned an invalid batch page envelope.";
            return CallStatus::TransportFailed;
        }
        BatchPageReadyPayload item{};
        if (!ReadExact(channel, &item, sizeof(item), probe, error)) {
            return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
        }
        std::shared_ptr<DecodedImage> image;
        if (!ReadSurfacePixelsLocked(channel, header, item.surface, item.pageIndex, image, error)) {
            ResetWorkerLocked(channel);
            return CallStatus::TransportFailed;
        }
        if (descriptors) {
            PdfPageDescriptor desc{};
            desc.widthDip = item.widthDip;
            desc.heightDip = item.heightDip;
            chunkDescriptors.emplace_back(item.pageIndex, desc);
        }
        chunkImages.emplace_back(item.pageIndex, std::move(image));
    }

    if (chunkImages.size() != pageCount) {
        error = L"PDF worker returned incomplete batch result.";
        return CallStatus::TransportFailed;
    }
    for (auto& entry : chunkImages) out.push_back(std::move(entry));
    if (descriptors) {
        for (auto& entry : chunkDescriptors) descriptors->push_back(std::move(entry));
    }
    return CallStatus::Success;
}

CallStatus PdfWorkerClient::RenderPngLocked(
    WorkerChannel& channel, const std::wstring& path, std::uint32_t pageIndex,
    const std::wstring& outputPath, std::uint32_t targetDpi, std::wstring& error,
    const PdfCancellationProbe& probe, std::uint64_t generation,
    FileIdentityRecord* committedIdentity) {
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (const CallStatus ensureStatus = EnsureWorkerLocked(channel, error, probe);
        ensureStatus != CallStatus::Success) {
        return ensureStatus;
    }
    if (path.empty() || outputPath.empty() || path.size() > kMaxPathChars ||
        outputPath.size() > kMaxPathChars) {
        error = L"PDF worker export path is invalid.";
        return CallStatus::OperationFailed;
    }
    ExportPayload payload{};
    payload.pageIndex = pageIndex;
    payload.targetDpi = targetDpi;
    payload.pathChars = static_cast<std::uint32_t>(path.size());
    payload.outputChars = static_cast<std::uint32_t>(outputPath.size());
    const std::uint64_t bytes64 = sizeof(payload) +
        static_cast<std::uint64_t>(path.size() + outputPath.size()) * sizeof(wchar_t);
    if (bytes64 > kMaxControlPayloadBytes) return CallStatus::OperationFailed;
    const RequestId id = NextRequestIdLocked(channel);
    const std::wstring temporaryPath = outputPath + L".qiewer-pdf-worker-tmp-" +
        std::to_wstring(channel.processId_) + L"-" + std::to_wstring(id);
    if (temporaryPath.size() > kMaxPathChars) {
        error = L"PDF worker export temporary path is too long.";
        return CallStatus::OperationFailed;
    }
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (!SendHeaderLocked(channel, MessageType::RenderPng, generation, static_cast<std::uint32_t>(bytes64), id, error, probe) ||
        !WriteExact(channel, &payload, sizeof(payload), error, probe) ||
        !WriteExact(channel, path.data(), static_cast<DWORD>(path.size() * sizeof(wchar_t)), error, probe) ||
        !WriteExact(channel, outputPath.data(), static_cast<DWORD>(outputPath.size() * sizeof(wchar_t)), error, probe)) {
        const bool cancelled = error == L"已取消";
        ResetWorkerLocked(channel);
        PreservePdfExportTemporaryDiagnostic(outputPath, temporaryPath, error, true);
        return cancelled ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    FileIdentityRecord remoteIdentity{};
    const CallStatus status = ReadExportResultLocked(
        channel, id, generation, probe, error, remoteIdentity);
    if (status == CallStatus::Success && committedIdentity) {
        *committedIdentity = remoteIdentity;
    }
    if (status != CallStatus::Success) {
        if (status == CallStatus::Cancelled || status == CallStatus::TransportFailed) {
            ResetWorkerLocked(channel);
        }
        PreservePdfExportTemporaryDiagnostic(
            outputPath, temporaryPath, error,
            status == CallStatus::Cancelled || status == CallStatus::TransportFailed);
    }
    return status;
}

CallStatus PdfWorkerClient::ExtractTextPagesLocked(
    WorkerChannel& channel, const std::wstring& path, std::vector<std::wstring>& pages,
    std::wstring& error, const PdfCancellationProbe& probe, std::uint64_t generation) {
    pages.clear();
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (const CallStatus ensureStatus = EnsureWorkerLocked(channel, error, probe);
        ensureStatus != CallStatus::Success) {
        return ensureStatus;
    }
    PathPayload payload{};
    payload.pathChars = static_cast<std::uint32_t>(path.size());
    const RequestId id = NextRequestIdLocked(channel);
    if (!SendPathLocked(channel, MessageType::ExtractTextPages, generation, payload, path, id, error, probe)) {
        const bool cancelled = error == L"已取消";
        ResetWorkerLocked(channel);
        return cancelled ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    fasticc::ipc::MessageHeader header{};
    if (!ReadHeader(channel, header, generation, probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (header.requestId != id) return CallStatus::TransportFailed;
    if (PdfType(header) == MessageType::Error) return ReadErrorLocked(channel, header, probe, error);
    if (PdfType(header) != MessageType::BlobReady || header.payloadSize != sizeof(BlobReadyPayload)) {
        error = L"PDF worker returned an invalid text blob.";
        return CallStatus::TransportFailed;
    }
    BlobReadyPayload result{};
    if (!ReadExact(channel, &result, sizeof(result), probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (result.lease.handleType != HandleType::Win32FileMapping ||
        result.lease.handleValue == 0u || result.lease.byteSize == 0u ||
        result.lease.resourceId != header.resourceId ||
        ValidateLease(result.lease) != ErrorCode::None) {
        error = L"PDF worker returned an invalid text shared resource.";
        std::wstring releaseError;
        if (ValidateLease(result.lease) == ErrorCode::None &&
            result.lease.resourceId == header.resourceId &&
            !ReleaseResourceLocked(channel, result.lease, releaseError)) {
            ResetWorkerLocked(channel);
        } else if (ValidateLease(result.lease) != ErrorCode::None ||
                   result.lease.resourceId != header.resourceId) {
            ResetWorkerLocked(channel);
        }
        return CallStatus::TransportFailed;
    }
    CpuSharedSurface shared;
    if (!AdoptResourceLocked(channel, header, result.lease, shared, error)) {
        std::wstring releaseError;
        if (!ReleaseResourceLocked(channel, result.lease, releaseError)) ResetWorkerLocked(channel);
        return CallStatus::TransportFailed;
    }
    if (!ReadSerializedStrings(shared.Data(), shared.ByteSize(), result.itemCount, pages)) {
        error = L"PDF worker text shared resource is malformed.";
        std::wstring releaseError;
        if (!ReleaseResourceLocked(channel, result.lease, releaseError)) ResetWorkerLocked(channel);
        return CallStatus::TransportFailed;
    }
    std::wstring releaseError;
    if (!ReleaseResourceLocked(channel, result.lease, releaseError)) ResetWorkerLocked(channel);
    return CallStatus::Success;
}

CallStatus PdfWorkerClient::SearchTextLocked(
    WorkerChannel& channel, const std::wstring& path, const std::wstring& query,
    PdfTextSearchReport& report, std::wstring& error,
    const PdfCancellationProbe& probe, std::uint64_t generation) {
    report = {};
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (const CallStatus ensureStatus = EnsureWorkerLocked(channel, error, probe);
        ensureStatus != CallStatus::Success) {
        return ensureStatus;
    }
    if (path.empty() || query.empty() || path.size() > kMaxPathChars || query.size() > kMaxQueryChars) {
        error = L"PDF worker search request is invalid.";
        return CallStatus::OperationFailed;
    }
    SearchPayload payload{};
    payload.pathChars = static_cast<std::uint32_t>(path.size());
    payload.queryChars = static_cast<std::uint32_t>(query.size());
    const std::uint64_t bytes64 = sizeof(payload) +
        static_cast<std::uint64_t>(path.size() + query.size()) * sizeof(wchar_t);
    if (bytes64 > kMaxControlPayloadBytes) return CallStatus::OperationFailed;
    const RequestId id = NextRequestIdLocked(channel);
    if (!SendHeaderLocked(channel, MessageType::SearchText, generation, static_cast<std::uint32_t>(bytes64), id, error, probe) ||
        !WriteExact(channel, &payload, sizeof(payload), error, probe) ||
        !WriteExact(channel, path.data(), static_cast<DWORD>(path.size() * sizeof(wchar_t)), error, probe) ||
        !WriteExact(channel, query.data(), static_cast<DWORD>(query.size() * sizeof(wchar_t)), error, probe)) {
        const bool cancelled = error == L"已取消";
        ResetWorkerLocked(channel);
        return cancelled ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    fasticc::ipc::MessageHeader header{};
    if (!ReadHeader(channel, header, generation, probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (header.requestId != id) return CallStatus::TransportFailed;
    if (PdfType(header) == MessageType::Error) return ReadErrorLocked(channel, header, probe, error);
    if (PdfType(header) != MessageType::SearchResult || header.payloadSize < sizeof(SearchResultPayload)) {
        error = L"PDF worker returned an invalid search result.";
        return CallStatus::TransportFailed;
    }
    SearchResultPayload result{};
    if (!ReadExact(channel, &result, sizeof(result), probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    const std::uint32_t remaining = header.payloadSize - sizeof(result);
    std::vector<std::byte> bytes(remaining);
    if (remaining != 0u && !ReadExact(channel, bytes.data(), remaining, probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (result.snippetCount > kMaxSnippetCount || result.geometryCount > kMaxSearchGeometryMatches) {
        error = L"PDF worker returned too many search results.";
        return CallStatus::TransportFailed;
    }
    const std::size_t geometryBytes = static_cast<std::size_t>(result.geometryCount) * sizeof(SearchGeometryRecord);
    if (geometryBytes > bytes.size()) {
        error = L"PDF worker search geometry is malformed.";
        return CallStatus::TransportFailed;
    }
    std::vector<SearchGeometryRecord> geometry(result.geometryCount);
    if (geometryBytes != 0u) std::memcpy(geometry.data(), bytes.data(), geometryBytes);
    std::vector<std::wstring> snippets;
    const std::byte* stringData = bytes.data() + geometryBytes;
    const std::size_t stringBytes = bytes.size() - geometryBytes;
    if (!ReadSerializedStrings(stringData, stringBytes, result.snippetCount, snippets)) {
        error = L"PDF worker search snippets are malformed.";
        return CallStatus::TransportFailed;
    }
    report.matchCount = static_cast<decltype(report.matchCount)>(result.matchCount);
    report.snippets = std::move(snippets);
    report.matches.clear();
    report.matches.reserve(geometry.size());
    for (const auto& record : geometry) {
        if (!(record.right > record.left && record.bottom > record.top)) continue;
        PdfTextMatch match{};
        match.pageIndex = record.pageIndex;
        match.startChar = record.startChar;
        match.charCount = record.charCount;
        match.rects.push_back(PdfTextMatchRect{record.left, record.top, record.right, record.bottom});
        report.matches.push_back(std::move(match));
    }
    return CallStatus::Success;
}

CallStatus PdfWorkerClient::HasTextLocked(
    WorkerChannel& channel, const std::wstring& path, bool& hasText,
    std::wstring& error, const PdfCancellationProbe& probe, std::uint64_t generation) {
    hasText = false;
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (const CallStatus ensureStatus = EnsureWorkerLocked(channel, error, probe);
        ensureStatus != CallStatus::Success) {
        return ensureStatus;
    }
    PathPayload payload{};
    payload.pathChars = static_cast<std::uint32_t>(path.size());
    const RequestId id = NextRequestIdLocked(channel);
    if (!SendPathLocked(channel, MessageType::HasText, generation, payload, path, id, error, probe)) {
        const bool cancelled = error == L"已取消";
        ResetWorkerLocked(channel);
        return cancelled ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    fasticc::ipc::MessageHeader header{};
    if (!ReadHeader(channel, header, generation, probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (header.requestId != id) return CallStatus::TransportFailed;
    if (PdfType(header) == MessageType::Error) return ReadErrorLocked(channel, header, probe, error);
    if (PdfType(header) != MessageType::BoolResult || header.payloadSize != sizeof(BoolResultPayload)) {
        error = L"PDF worker returned an invalid text-layer result.";
        return CallStatus::TransportFailed;
    }
    BoolResultPayload result{};
    if (!ReadExact(channel, &result, sizeof(result), probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    hasText = result.value != 0u;
    return CallStatus::Success;
}

#define QIEWER_PDF_RETRY_CALL(channel, expr) \
    do { \
        error.clear(); \
        CallStatus status = (expr); \
        if (status == CallStatus::TransportFailed) { \
            AppendWorkerExitDiagnosticLocked((channel), error); \
            ResetWorkerLocked((channel)); \
            error.clear(); \
            status = (expr); \
            if (status == CallStatus::TransportFailed) { \
                AppendWorkerExitDiagnosticLocked((channel), error); \
                ResetWorkerLocked((channel)); \
            } \
        } \
        return status; \
    } while (false)

CallStatus PdfWorkerClient::Open(
    const std::wstring& path, std::uint32_t& pageCount, std::wstring& error,
    const PdfCancellationProbe& probe, std::uint64_t generation) {
    return Open(path, pageCount, error, probe, generation, nullptr);
}

CallStatus PdfWorkerClient::Open(
    const std::wstring& path, std::uint32_t& pageCount, std::wstring& error,
    const std::atomic<bool>* cancel, std::uint64_t generation) {
    if (!cancel) return Open(path, pageCount, error, PdfCancellationProbe{}, generation, nullptr);
    return Open(path, pageCount, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }), generation, nullptr);
}

CallStatus PdfWorkerClient::Open(
    const std::wstring& path, std::uint32_t& pageCount, std::wstring& error,
    const PdfCancellationProbe& probe, std::uint64_t generation, std::uint64_t* sessionLease) {
    std::lock_guard<std::mutex> lock(foregroundChannel_.ioMutex_);
    error.clear();
    if (sessionLease) *sessionLease = 0u;
    if (probe && probe()) return CallStatus::Cancelled;
    // Protocol v1.3: do NOT kill the warm foreground worker on Open!
    // The worker maintains a 4-document LRU keyed by path + FileIdentityRecord
    // so compare-mode dual PDFs stay cached while replaced files reopen cleanly.
    CallStatus status = OpenLocked(foregroundChannel_, path, pageCount, error, probe, generation);
    if (RetryableTransportFailureLocked(status, error)) {
        ResetWorkerLocked(foregroundChannel_);
        status = OpenLocked(foregroundChannel_, path, pageCount, error, probe, generation);
    }
    if (status == CallStatus::Success) {
        if (sessionLease) {
            std::lock_guard<std::mutex> leaseLock(leaseMutex_);
            do {
                ++sessionLeaseSerial_;
            } while (sessionLeaseSerial_ == 0u ||
                activeSessionLeases_.find(sessionLeaseSerial_) != activeSessionLeases_.end());
            activeSessionLeases_.insert(sessionLeaseSerial_);
            *sessionLease = sessionLeaseSerial_;
        }
    } else if (status == CallStatus::Cancelled || status == CallStatus::TransportFailed) {
        if (status == CallStatus::TransportFailed) {
            AppendWorkerExitDiagnosticLocked(foregroundChannel_, error);
        }
        ResetWorkerLocked(foregroundChannel_);
    }
    return status;
}

CallStatus PdfWorkerClient::Open(
    const std::wstring& path, std::uint32_t& pageCount, std::wstring& error,
    const std::atomic<bool>* cancel, std::uint64_t generation, std::uint64_t* sessionLease) {
    if (!cancel) return Open(path, pageCount, error, PdfCancellationProbe{}, generation, sessionLease);
    return Open(path, pageCount, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }), generation, sessionLease);
}

void PdfWorkerClient::ReleaseSession(std::uint64_t sessionLease) noexcept {
    if (sessionLease == 0u) return;
    bool retireWorkers = false;
    {
        std::lock_guard<std::mutex> leaseLock(leaseMutex_);
        if (activeSessionLeases_.erase(sessionLease) != 0u && activeSessionLeases_.empty()) {
            retireWorkers = true;
        }
    }
    if (retireWorkers) {
        std::scoped_lock lock(foregroundChannel_.ioMutex_, backgroundChannel_.ioMutex_);
        // Re-check under both locks in case a concurrent Open acquired a new lease.
        std::lock_guard<std::mutex> leaseLock(leaseMutex_);
        if (activeSessionLeases_.empty()) {
            ResetWorkerLocked(foregroundChannel_);
            ResetWorkerLocked(backgroundChannel_);
        }
    }
}

CallStatus PdfWorkerClient::PageDescriptor(
    const std::wstring& path, std::uint32_t pageIndex, PdfPageDescriptor& descriptor,
    std::wstring& error, const PdfCancellationProbe& probe, std::uint64_t generation) {
    std::lock_guard<std::mutex> lock(foregroundChannel_.ioMutex_);
    QIEWER_PDF_RETRY_CALL(
        foregroundChannel_,
        PageDescriptorLocked(foregroundChannel_, path, pageIndex, descriptor, error, probe, generation));
}

CallStatus PdfWorkerClient::PageDescriptor(
    const std::wstring& path, std::uint32_t pageIndex, PdfPageDescriptor& descriptor,
    std::wstring& error, const std::atomic<bool>* cancel, std::uint64_t generation) {
    if (!cancel) return PageDescriptor(path, pageIndex, descriptor, error, PdfCancellationProbe{}, generation);
    return PageDescriptor(path, pageIndex, descriptor, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }), generation);
}

CallStatus PdfWorkerClient::RenderPreview(
    const std::wstring& path, std::uint32_t pageIndex, std::uint32_t maximumEdge,
    std::shared_ptr<DecodedImage>& image, std::wstring& error,
    const PdfCancellationProbe& probe, std::uint64_t generation) {
    std::lock_guard<std::mutex> lock(foregroundChannel_.ioMutex_);
    QIEWER_PDF_RETRY_CALL(
        foregroundChannel_,
        RenderPreviewLocked(foregroundChannel_, path, pageIndex, maximumEdge, image, error, probe, generation));
}

CallStatus PdfWorkerClient::RenderPreview(
    const std::wstring& path, std::uint32_t pageIndex, std::uint32_t maximumEdge,
    std::shared_ptr<DecodedImage>& image, std::wstring& error,
    const std::atomic<bool>* cancel, std::uint64_t generation) {
    if (!cancel) return RenderPreview(path, pageIndex, maximumEdge, image, error, PdfCancellationProbe{}, generation);
    return RenderPreview(path, pageIndex, maximumEdge, image, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }), generation);
}

CallStatus PdfWorkerClient::RenderPreviewRegion(
    const std::wstring& path, std::uint32_t pageIndex, const PdfPageRegionSpec& region,
    std::shared_ptr<DecodedImage>& image, std::wstring& error,
    const PdfCancellationProbe& probe, std::uint64_t generation) {
    if (!region.Valid()) {
        image.reset();
        error = L"PDF 局部渲染区域无效";
        return CallStatus::OperationFailed;
    }
    std::lock_guard<std::mutex> lock(foregroundChannel_.ioMutex_);
    QIEWER_PDF_RETRY_CALL(
        foregroundChannel_,
        RenderPreviewRegionLocked(foregroundChannel_, path, pageIndex, region, image, error, probe, generation));
}

CallStatus PdfWorkerClient::RenderPreviewRegion(
    const std::wstring& path, std::uint32_t pageIndex, const PdfPageRegionSpec& region,
    std::shared_ptr<DecodedImage>& image, std::wstring& error,
    const std::atomic<bool>* cancel, std::uint64_t generation) {
    if (!cancel) return RenderPreviewRegion(path, pageIndex, region, image, error, PdfCancellationProbe{}, generation);
    return RenderPreviewRegion(path, pageIndex, region, image, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }), generation);
}

CallStatus PdfWorkerClient::RenderPreviewBatch(
    const std::wstring& path,
    const std::vector<std::uint32_t>& pageIndices,
    std::uint32_t maximumEdge,
    std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
    std::vector<std::pair<std::uint32_t, PdfPageDescriptor>>* descriptors,
    std::wstring& error,
    const PdfCancellationProbe& probe,
    std::uint64_t generation) {
    out.clear();
    if (descriptors) descriptors->clear();
    error.clear();
    if (pageIndices.empty()) return CallStatus::Success;
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }

    // Batch thumbnails run on the dedicated background channel so foreground
    // page flips and descriptors are never blocked by thumbnail walls.
    std::lock_guard<std::mutex> lock(backgroundChannel_.ioMutex_);
    out.reserve(pageIndices.size());
    if (descriptors) descriptors->reserve(pageIndices.size());

    std::size_t offset = 0u;
    while (offset < pageIndices.size()) {
        if (probe && probe()) {
            error = L"已取消";
            return CallStatus::Cancelled;
        }
        const std::uint32_t chunkCount = static_cast<std::uint32_t>(
            std::min<std::size_t>(kPdfRingSlotCount, pageIndices.size() - offset));
        CallStatus status = RenderPreviewBatchChunkLocked(
            backgroundChannel_, path, pageIndices.data() + offset, chunkCount,
            maximumEdge, out, descriptors, error, probe, generation);
        if (status == CallStatus::TransportFailed) {
            AppendWorkerExitDiagnosticLocked(backgroundChannel_, error);
            ResetWorkerLocked(backgroundChannel_);
            error.clear();
            status = RenderPreviewBatchChunkLocked(
                backgroundChannel_, path, pageIndices.data() + offset, chunkCount,
                maximumEdge, out, descriptors, error, probe, generation);
            if (status == CallStatus::TransportFailed) {
                AppendWorkerExitDiagnosticLocked(backgroundChannel_, error);
                ResetWorkerLocked(backgroundChannel_);
            }
        }
        if (status != CallStatus::Success) return status;
        offset += chunkCount;
    }
    return CallStatus::Success;
}

CallStatus PdfWorkerClient::RenderPng(
    const std::wstring& path, std::uint32_t pageIndex, const std::wstring& outputPath,
    std::uint32_t targetDpi, std::wstring& error, const PdfCancellationProbe& probe,
    std::uint64_t generation, FileIdentityRecord* committedIdentity) {
    // Export runs on backgroundChannel_ so multi-page PNG export never blocks
    // interactive foreground browsing/page flips.
    std::lock_guard<std::mutex> lock(backgroundChannel_.ioMutex_);
    error.clear();
    if (committedIdentity) *committedIdentity = {};
    const CallStatus status = RenderPngLocked(
        backgroundChannel_, path, pageIndex, outputPath, targetDpi,
        error, probe, generation, committedIdentity);
    if (status == CallStatus::TransportFailed) {
        AppendWorkerExitDiagnosticLocked(backgroundChannel_, error);
        ResetWorkerLocked(backgroundChannel_);
    }
    return status;
}

CallStatus PdfWorkerClient::RenderPng(
    const std::wstring& path, std::uint32_t pageIndex, const std::wstring& outputPath,
    std::uint32_t targetDpi, std::wstring& error, const std::atomic<bool>* cancel,
    std::uint64_t generation, FileIdentityRecord* committedIdentity) {
    if (!cancel) return RenderPng(path, pageIndex, outputPath, targetDpi, error,
        PdfCancellationProbe{}, generation, committedIdentity);
    return RenderPng(path, pageIndex, outputPath, targetDpi, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }),
        generation, committedIdentity);
}

CallStatus PdfWorkerClient::ExtractTextPages(
    const std::wstring& path, std::vector<std::wstring>& pages, std::wstring& error,
    const PdfCancellationProbe& probe, std::uint64_t generation) {
    std::lock_guard<std::mutex> lock(backgroundChannel_.ioMutex_);
    QIEWER_PDF_RETRY_CALL(
        backgroundChannel_,
        ExtractTextPagesLocked(backgroundChannel_, path, pages, error, probe, generation));
}

CallStatus PdfWorkerClient::ExtractTextPages(
    const std::wstring& path, std::vector<std::wstring>& pages, std::wstring& error,
    const std::atomic<bool>* cancel, std::uint64_t generation) {
    if (!cancel) return ExtractTextPages(path, pages, error, PdfCancellationProbe{}, generation);
    return ExtractTextPages(path, pages, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }), generation);
}

CallStatus PdfWorkerClient::SearchText(
    const std::wstring& path, const std::wstring& query, PdfTextSearchReport& report,
    std::wstring& error, const PdfCancellationProbe& probe, std::uint64_t generation) {
    std::lock_guard<std::mutex> lock(backgroundChannel_.ioMutex_);
    QIEWER_PDF_RETRY_CALL(
        backgroundChannel_,
        SearchTextLocked(backgroundChannel_, path, query, report, error, probe, generation));
}

CallStatus PdfWorkerClient::SearchText(
    const std::wstring& path, const std::wstring& query, PdfTextSearchReport& report,
    std::wstring& error, const std::atomic<bool>* cancel, std::uint64_t generation) {
    if (!cancel) return SearchText(path, query, report, error, PdfCancellationProbe{}, generation);
    return SearchText(path, query, report, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }), generation);
}

CallStatus PdfWorkerClient::HasText(
    const std::wstring& path, bool& hasText, std::wstring& error,
    const PdfCancellationProbe& probe, std::uint64_t generation) {
    std::lock_guard<std::mutex> lock(backgroundChannel_.ioMutex_);
    QIEWER_PDF_RETRY_CALL(
        backgroundChannel_,
        HasTextLocked(backgroundChannel_, path, hasText, error, probe, generation));
}

CallStatus PdfWorkerClient::HasText(
    const std::wstring& path, bool& hasText, std::wstring& error,
    const std::atomic<bool>* cancel, std::uint64_t generation) {
    if (!cancel) return HasText(path, hasText, error, PdfCancellationProbe{}, generation);
    return HasText(path, hasText, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }), generation);
}

#undef QIEWER_PDF_RETRY_CALL

bool PdfWorkerClient::SetCacheQuota(std::uint64_t bytes, std::wstring& error) {
    const std::uint64_t clamped = std::min(bytes, kMaximumRenderCacheQuota);
    desiredCacheQuota_.store(clamped, std::memory_order_release);

    const auto applyQuota = [&](WorkerChannel& channel, bool ensureLaunch) -> bool {
        std::lock_guard<std::mutex> lock(channel.ioMutex_);
        const bool wasAlive = WorkerAliveLocked(channel);
        if (!wasAlive && !ensureLaunch) return true;
        if (EnsureWorkerLocked(channel, error) != CallStatus::Success) return false;
        if (!wasAlive) return true;
        CacheQuotaPayload payload{};
        payload.bytes = clamped;
        const RequestId id = NextRequestIdLocked(channel);
        if (!SendHeaderLocked(channel, MessageType::SetCacheQuota, 0u, sizeof(payload), id, error) ||
            !WriteExact(channel, &payload, sizeof(payload), error)) {
            ResetWorkerLocked(channel);
            return false;
        }
        if (ReadResultLocked(channel, id, 0u, {}, error) != CallStatus::Success) {
            ResetWorkerLocked(channel);
            return false;
        }
        return true;
    };

    const bool fgOk = applyQuota(foregroundChannel_, true);
    std::wstring bgIgnored;
    (void)applyQuota(backgroundChannel_, false);
    return fgOk;
}

bool PdfWorkerClient::CrashProbeForTest(std::wstring& error) {
    std::lock_guard<std::mutex> lock(foregroundChannel_.ioMutex_);
    if (EnsureWorkerLocked(foregroundChannel_, error) != CallStatus::Success) return false;
    const RequestId id = NextRequestIdLocked(foregroundChannel_);
    if (!SendHeaderLocked(foregroundChannel_, MessageType::CrashProbe, 0u, 0u, id, error)) {
        ResetWorkerLocked(foregroundChannel_);
        return false;
    }
    fasticc::ipc::MessageHeader ignored{};
    const bool unexpectedlyReplied = ReadHeader(foregroundChannel_, ignored, 0u, {}, error);
    if (unexpectedlyReplied) {
        error = L"PDF worker crash probe unexpectedly replied.";
        return false;
    }
    ResetWorkerLocked(foregroundChannel_);
    return true;
}

std::uint32_t PdfWorkerClient::WorkerProcessIdForTest() const noexcept {
    std::lock_guard<std::mutex> lock(foregroundChannel_.ioMutex_);
    return static_cast<std::uint32_t>(foregroundChannel_.processId_);
}

std::uint32_t PdfWorkerClient::BackgroundWorkerProcessIdForTest() const noexcept {
    std::lock_guard<std::mutex> lock(backgroundChannel_.ioMutex_);
    return static_cast<std::uint32_t>(backgroundChannel_.processId_);
}

std::uint64_t PdfWorkerClient::ResourceTransferAttemptsForTest() const noexcept {
    return resourceTransferAttempts_.load(std::memory_order_relaxed);
}

void PdfWorkerClient::Shutdown() noexcept {
    std::scoped_lock lock(foregroundChannel_.ioMutex_, backgroundChannel_.ioMutex_);
    ShutdownChannelLocked(foregroundChannel_);
    ShutdownChannelLocked(backgroundChannel_);
    std::lock_guard<std::mutex> leaseLock(leaseMutex_);
    activeSessionLeases_.clear();
}

} // namespace fasticc::ipc::pdfworker

#else

namespace fasticc::ipc::pdfworker {
PdfWorkerClient& PdfWorkerClient::Shared() noexcept {
    static PdfWorkerClient instance;
    return instance;
}
PdfWorkerClient::~PdfWorkerClient() = default;
std::uint32_t PdfWorkerClient::WorkerProcessIdForTest() const noexcept { return 0u; }
std::uint32_t PdfWorkerClient::BackgroundWorkerProcessIdForTest() const noexcept { return 0u; }
std::uint64_t PdfWorkerClient::ResourceTransferAttemptsForTest() const noexcept { return 0u; }
}
#endif
