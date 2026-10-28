#include "pdf_worker_client_win.h"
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

constexpr DWORD kPollMilliseconds = 15u;
constexpr ULONGLONG kResponseTimeoutMilliseconds = 30000u;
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
    const DWORD length = GetEnvironmentVariableW(
        L"QIEWER_CONTROLLED_GUI_TEST", value, static_cast<DWORD>(std::size(value)));
    return length == 1u && value[0] == L'1';
}

ULONGLONG ResponseTimeoutMilliseconds() noexcept {
    // This narrow test hook lets the facade test exercise the same timeout /
    // reset path without waiting thirty seconds.  The production default is
    // unchanged and values below two polling intervals are ignored.
    if (!ControlledPdfTestHooksEnabled()) return kResponseTimeoutMilliseconds;
    wchar_t value[16]{};
    const DWORD length = GetEnvironmentVariableW(
        L"QIEWER_PDF_TEST_RESPONSE_TIMEOUT_MS", value, static_cast<DWORD>(std::size(value)));
    if (length == 0u || length >= std::size(value)) return kResponseTimeoutMilliseconds;
    wchar_t* end = nullptr;
    const unsigned long parsed = std::wcstoul(value, &end, 10);
    if (end == value || *end != L'\0' || parsed < kPollMilliseconds * 2u ||
        parsed > kResponseTimeoutMilliseconds) return kResponseTimeoutMilliseconds;
    return static_cast<ULONGLONG>(parsed);
}

void PreservePdfExportTemporaryDiagnostic(
    const std::wstring& outputPath, const std::wstring& envelopePath,
    std::wstring& error, bool publicationUnknown) noexcept {
    // A terminated worker does not provide the creator identity for either
    // stage.  The request-derived names are useful diagnostics only; deleting
    // by path could remove a later occupant after a process-id/request-id
    // reuse or a pathname race.  The worker deletes the inner stage through
    // its still-open creator handle on ordinary cancellation/error paths.  If
    // the host had to terminate it, retain both unknown objects for diagnosis.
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
        // Diagnostics must never turn a transport failure into an exception.
    }
}

std::wstring WorkerPath() {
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
    const DWORD count = GetEnvironmentVariableW(L"QIEWER_PDF_WORKER", value, static_cast<DWORD>(std::size(value)));
    return count > 0u && count < std::size(value) && value[0] == L'0' && value[1] == L'\0';
}

bool PdfWorkerClient::WorkerAliveLocked() const noexcept {
    if (!process_) return false;
    return WaitForSingleObject(process_.Get(), 0u) == WAIT_TIMEOUT;
}

void PdfWorkerClient::ResetWorkerLocked() noexcept {
    commandWrite_.Reset();
    responseRead_.Reset();
    job_.Reset();
    // Job teardown is asynchronous. Keep our child handle until its backend
    // has actually exited, otherwise an immediate same-path open/replace can
    // still see the old PDF stream locked after ReleaseSession returned.
    if (process_) (void)WaitForSingleObject(process_.Get(), 1000u);
    process_.Reset();
    processId_ = 0u;
}

void PdfWorkerClient::AppendWorkerExitDiagnosticLocked(std::wstring& error) const {
    if (!process_) return;
    DWORD code = STILL_ACTIVE;
    if (GetExitCodeProcess(process_.Get(), &code) && code != STILL_ACTIVE) {
        error += L" (worker exit=" + std::to_wstring(code) + L")";
    }
}

bool PdfWorkerClient::LaunchWorkerLocked(std::wstring& error) {
    const std::wstring workerPath = WorkerPath();
    if (workerPath.empty() || GetFileAttributesW(workerPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        error = L"PDF worker executable is unavailable.";
        return false;
    }

    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;

    HANDLE commandReadRaw = nullptr;
    HANDLE commandWriteRaw = nullptr;
    HANDLE responseReadRaw = nullptr;
    HANDLE responseWriteRaw = nullptr;
    if (!CreatePipe(&commandReadRaw, &commandWriteRaw, &security, 0u) ||
        !CreatePipe(&responseReadRaw, &responseWriteRaw, &security, 0u)) {
        if (commandReadRaw) CloseHandle(commandReadRaw);
        if (commandWriteRaw) CloseHandle(commandWriteRaw);
        if (responseReadRaw) CloseHandle(responseReadRaw);
        if (responseWriteRaw) CloseHandle(responseWriteRaw);
        error = L"PDF worker: failed to create control pipes.";
        return false;
    }

    UniqueWinHandle commandRead(commandReadRaw);
    UniqueWinHandle commandWrite(commandWriteRaw);
    UniqueWinHandle responseRead(responseReadRaw);
    UniqueWinHandle responseWrite(responseWriteRaw);
    SetHandleInformation(commandWrite.Get(), HANDLE_FLAG_INHERIT, 0u);
    SetHandleInformation(responseRead.Get(), HANDLE_FLAG_INHERIT, 0u);

    SIZE_T attributeBytes = 0u;
    InitializeProcThreadAttributeList(nullptr, 1u, 0u, &attributeBytes);
    if (attributeBytes == 0u) {
        error = L"PDF worker: failed to size process attributes.";
        return false;
    }
    std::vector<std::byte> storage(attributeBytes);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(attributes, 1u, 0u, &attributeBytes)) {
        error = L"PDF worker: failed to initialize process attributes.";
        return false;
    }
    struct AttributeGuard final {
        LPPROC_THREAD_ATTRIBUTE_LIST value = nullptr;
        ~AttributeGuard() { if (value) DeleteProcThreadAttributeList(value); }
    } guard{attributes};

    HANDLE inherited[] = {commandRead.Get(), responseWrite.Get()};
    if (!UpdateProcThreadAttribute(
            attributes, 0u, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
            inherited, sizeof(inherited), nullptr, nullptr)) {
        error = L"PDF worker: failed to restrict inherited handles.";
        return false;
    }

    std::wstring commandLine = L"\"" + workerPath + L"\" --qiewer-pdf-worker " +
        std::to_wstring(reinterpret_cast<std::uintptr_t>(commandRead.Get())) + L" " +
        std::to_wstring(reinterpret_cast<std::uintptr_t>(responseWrite.Get()));
    std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
    mutableCommand.push_back(L'\0');

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = attributes;
    PROCESS_INFORMATION processInfo{};
    const BOOL created = CreateProcessW(
        workerPath.c_str(), mutableCommand.data(), nullptr, nullptr, TRUE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
        nullptr, nullptr, &startup.StartupInfo, &processInfo);
    if (!created) {
        error = L"PDF worker: CreateProcess failed.";
        return false;
    }
    UniqueWinHandle process(processInfo.hProcess);
    UniqueWinHandle thread(processInfo.hThread);

    UniqueWinHandle job(CreateJobObjectW(nullptr, nullptr));
    if (!job) {
        TerminateProcess(process.Get(), 0xE101u);
        error = L"PDF worker: failed to create cleanup job.";
        return false;
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job.Get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)) ||
        !AssignProcessToJobObject(job.Get(), process.Get())) {
        TerminateProcess(process.Get(), 0xE102u);
        error = L"PDF worker: failed to bind cleanup job.";
        return false;
    }

    commandRead.Reset();
    responseWrite.Reset();
    commandWrite_ = std::move(commandWrite);
    responseRead_ = std::move(responseRead);
    process_ = std::move(process);
    job_ = std::move(job);
    processId_ = processInfo.dwProcessId;
    return true;
}

bool PdfWorkerClient::EnsureWorkerLocked(
    std::wstring& error, const PdfCancellationProbe& probe) {
    if (probe && probe()) {
        error = L"已取消";
        return false;
    }
    if (DisabledByEnvironment()) {
        error = L"PDF worker is disabled.";
        return false;
    }
    if (WorkerAliveLocked()) return true;
    ResetWorkerLocked();
    if (!LaunchWorkerLocked(error)) return false;
    if (probe && probe()) {
        error = L"已取消";
        ResetWorkerLocked();
        return false;
    }
    if (desiredCacheQuota_ == kDefaultRenderCacheQuota) return true;

    CacheQuotaPayload payload{};
    payload.bytes = desiredCacheQuota_;
    const RequestId id = NextRequestIdLocked();
    if (!SendHeaderLocked(MessageType::SetCacheQuota, 0u, sizeof(payload), id, error, probe) ||
        !WriteExact(commandWrite_.Get(), &payload, sizeof(payload), error, probe) ||
        ReadResultLocked(id, 0u, probe, error) != CallStatus::Success) {
        ResetWorkerLocked();
        return false;
    }
    return true;
}

bool PdfWorkerClient::WriteExact(
    HANDLE handle, const void* data, DWORD bytes, std::wstring& error,
    const PdfCancellationProbe& probe) const {
    const auto* cursor = static_cast<const std::byte*>(data);
    DWORD remaining = bytes;
    while (remaining != 0u) {
        if (probe && probe()) {
            error = L"已取消";
            return false;
        }
        DWORD written = 0u;
        if (!WriteFile(handle, cursor, remaining, &written, nullptr) || written == 0u) {
            const DWORD code = GetLastError();
            error = IsBrokenPipeError(code) ? L"PDF worker pipe is broken." : L"PDF worker write failed.";
            return false;
        }
        cursor += written;
        remaining -= written;
    }
    return true;
}

bool PdfWorkerClient::ReadExact(
    HANDLE handle, void* data, DWORD bytes, const PdfCancellationProbe& probe, std::wstring& error) {
    auto* cursor = static_cast<std::byte*>(data);
    DWORD remaining = bytes;
    const ULONGLONG deadline = GetTickCount64() + ResponseTimeoutMilliseconds();
    while (remaining != 0u) {
        if (probe && probe()) {
            if (process_) TerminateProcess(process_.Get(), 0xE1CAu);
            error = L"已取消";
            ResetWorkerLocked();
            return false;
        }
        DWORD available = 0u;
        if (!PeekNamedPipe(handle, nullptr, 0u, nullptr, &available, nullptr)) {
            const DWORD code = GetLastError();
            error = IsBrokenPipeError(code) ? L"PDF worker pipe is broken." : L"PDF worker read failed.";
            return false;
        }
        if (available == 0u) {
            if (!WorkerAliveLocked()) {
                error = L"PDF worker exited before replying.";
                return false;
            }
            if (GetTickCount64() >= deadline) {
                if (process_) TerminateProcess(process_.Get(), 0xE1F0u);
                error = L"PDF worker response timed out.";
                ResetWorkerLocked();
                return false;
            }
            Sleep(kPollMilliseconds);
            continue;
        }
        DWORD read = 0u;
        const DWORD request = std::min(remaining, available);
        if (!ReadFile(handle, cursor, request, &read, nullptr) || read == 0u) {
            const DWORD code = GetLastError();
            error = IsBrokenPipeError(code) ? L"PDF worker pipe is broken." : L"PDF worker read failed.";
            return false;
        }
        cursor += read;
        remaining -= read;
    }
    return true;
}

RequestId PdfWorkerClient::NextRequestIdLocked() noexcept {
    ++requestId_;
    if (requestId_ == 0u) ++requestId_;
    return requestId_;
}

bool PdfWorkerClient::SendHeaderLocked(
    MessageType type, std::uint64_t generation, std::uint32_t payloadSize,
    RequestId requestId, std::wstring& error, const PdfCancellationProbe& probe) {
    fasticc::ipc::MessageHeader header{};
    header.version = kPdfProtocolVersion;
    header.type = WireType(type);
    header.payloadSize = payloadSize;
    header.requestId = requestId;
    header.generation = fasticc::GenerationTag(generation);
    return WriteExact(commandWrite_.Get(), &header, sizeof(header), error, probe);
}

template <typename Payload>
bool PdfWorkerClient::SendPathLocked(
    MessageType type, std::uint64_t generation, const Payload& payload,
    const std::wstring& path, RequestId requestId, std::wstring& error,
    const PdfCancellationProbe& probe) {
    const std::uint64_t pathBytes64 = static_cast<std::uint64_t>(path.size()) * sizeof(wchar_t);
    const std::uint64_t total64 = sizeof(Payload) + pathBytes64;
    if (path.empty() || path.size() > kMaxPathChars || total64 > kMaxControlPayloadBytes) {
        error = L"PDF worker: invalid path payload.";
        return false;
    }
    if (!SendHeaderLocked(type, generation, static_cast<std::uint32_t>(total64), requestId, error, probe) ||
        !WriteExact(commandWrite_.Get(), &payload, sizeof(payload), error, probe)) {
        return false;
    }
    return WriteExact(commandWrite_.Get(), path.data(), static_cast<DWORD>(pathBytes64), error, probe);
}

bool PdfWorkerClient::ReadHeader(
    HANDLE handle, fasticc::ipc::MessageHeader& header, std::uint64_t generation,
    const PdfCancellationProbe& probe, std::wstring& error) {
    if (!ReadExact(handle, &header, sizeof(header), probe, error)) return false;
    if (pdfworker::ValidateHeader(header) != ErrorCode::None || header.generation.Value() != generation) {
        error = L"PDF worker returned an invalid or stale envelope.";
        return false;
    }
    return true;
}

bool PdfWorkerClient::AdoptResourceLocked(
    const fasticc::ipc::MessageHeader& header, const ResourceLease& lease,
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
    if (!process_) {
        error = L"PDF worker process is unavailable for resource transfer.";
        return false;
    }

    const HANDLE source = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(lease.handleValue));
    HANDLE localRaw = nullptr;
    resourceTransferAttempts_.fetch_add(1u, std::memory_order_relaxed);
    if (!DuplicateHandle(
            process_.Get(), source, GetCurrentProcess(), &localRaw,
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
    // OpenInherited moved the same handle value into the surface RAII owner.
    (void)local.Release();
    return true;
}

bool PdfWorkerClient::ReleaseResourceLocked(const ResourceLease& lease, std::wstring& error) {
    if (lease.resourceId == 0u || lease.leaseId == 0u) return false;
    ResourceReleasePayload payload{};
    payload.resourceId = lease.resourceId;
    payload.leaseId = lease.leaseId;

    fasticc::ipc::MessageHeader header{};
    header.version = kPdfProtocolVersion;
    header.type = WireType(MessageType::ReleaseResource);
    header.payloadSize = sizeof(payload);
    header.requestId = NextRequestIdLocked();
    header.resourceId = lease.resourceId;
    if (!WriteExact(commandWrite_.Get(), &header, sizeof(header), error) ||
        !WriteExact(commandWrite_.Get(), &payload, sizeof(payload), error)) {
        return false;
    }
    return ReadResultLocked(header.requestId, 0u, {}, error) == CallStatus::Success;
}

CallStatus PdfWorkerClient::ReadErrorLocked(
    const fasticc::ipc::MessageHeader& header,
    const PdfCancellationProbe& probe, std::wstring& error) {
    if (header.payloadSize < sizeof(ResultPayload)) {
        error = L"PDF worker returned a truncated error.";
        return CallStatus::TransportFailed;
    }
    ResultPayload payload{};
    if (!ReadExact(responseRead_.Get(), &payload, sizeof(payload), probe, error)) {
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
        !ReadExact(responseRead_.Get(), message.data(), static_cast<DWORD>(messageBytes64), probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    error = message.empty() ? L"PDF worker request failed." : std::move(message);
    return payload.status == Status::Cancelled ? CallStatus::Cancelled : CallStatus::OperationFailed;
}

CallStatus PdfWorkerClient::ReadResultLocked(
    RequestId requestId, std::uint64_t generation,
    const PdfCancellationProbe& probe, std::wstring& error) {
    fasticc::ipc::MessageHeader header{};
    if (!ReadHeader(responseRead_.Get(), header, generation, probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (header.requestId != requestId) {
        error = L"PDF worker returned a mismatched request id.";
        return CallStatus::TransportFailed;
    }
    if (PdfType(header) == MessageType::Error) return ReadErrorLocked(header, probe, error);
    if (PdfType(header) != MessageType::Result || header.payloadSize != 0u) {
        error = L"PDF worker returned an unexpected result.";
        return CallStatus::TransportFailed;
    }
    return CallStatus::Success;
}

CallStatus PdfWorkerClient::ReadExportResultLocked(
    RequestId requestId, std::uint64_t generation,
    const PdfCancellationProbe& probe, std::wstring& error,
    FileIdentityRecord& committedIdentity) {
    committedIdentity = {};
    fasticc::ipc::MessageHeader header{};
    if (!ReadHeader(responseRead_.Get(), header, generation, probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (header.requestId != requestId) {
        error = L"PDF worker returned a mismatched request id.";
        return CallStatus::TransportFailed;
    }
    if (PdfType(header) == MessageType::Error) return ReadErrorLocked(header, probe, error);
    if (PdfType(header) != MessageType::ExportResult ||
        header.payloadSize != sizeof(ExportResultPayload)) {
        error = L"PDF worker returned an invalid export result payload.";
        return CallStatus::TransportFailed;
    }
    ExportResultPayload payload{};
    if (!ReadExact(responseRead_.Get(), &payload, sizeof(payload), probe, error)) {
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
    const std::wstring& path, std::uint32_t& pageCount, std::wstring& error,
    const PdfCancellationProbe& probe, std::uint64_t generation) {
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (!EnsureWorkerLocked(error, probe)) {
        if (error == L"已取消") return CallStatus::Cancelled;
        return DisabledByEnvironment() ? CallStatus::Disabled : CallStatus::TransportFailed;
    }
    PathPayload payload{};
    payload.pathChars = static_cast<std::uint32_t>(path.size());
    const RequestId id = NextRequestIdLocked();
    if (!SendPathLocked(MessageType::Open, generation, payload, path, id, error, probe)) {
        const bool cancelled = error == L"已取消";
        ResetWorkerLocked();
        return cancelled ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    fasticc::ipc::MessageHeader header{};
    if (!ReadHeader(responseRead_.Get(), header, generation, probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (header.requestId != id) return CallStatus::TransportFailed;
    if (PdfType(header) == MessageType::Error) return ReadErrorLocked(header, probe, error);
    if (PdfType(header) != MessageType::OpenResult || header.payloadSize != sizeof(OpenResultPayload)) {
        error = L"PDF worker returned an invalid open result.";
        return CallStatus::TransportFailed;
    }
    OpenResultPayload result{};
    if (!ReadExact(responseRead_.Get(), &result, sizeof(result), probe, error)) {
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
    const std::wstring& path, std::uint32_t pageIndex, PdfPageDescriptor& descriptor,
    std::wstring& error, const PdfCancellationProbe& probe, std::uint64_t generation) {
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (!EnsureWorkerLocked(error, probe)) {
        if (error == L"已取消") return CallStatus::Cancelled;
        return DisabledByEnvironment() ? CallStatus::Disabled : CallStatus::TransportFailed;
    }
    PagePayload payload{};
    payload.pageIndex = pageIndex;
    payload.pathChars = static_cast<std::uint32_t>(path.size());
    const RequestId id = NextRequestIdLocked();
    if (!SendPathLocked(MessageType::PageDescriptor, generation, payload, path, id, error, probe)) {
        const bool cancelled = error == L"已取消";
        ResetWorkerLocked();
        return cancelled ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    fasticc::ipc::MessageHeader header{};
    if (!ReadHeader(responseRead_.Get(), header, generation, probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (header.requestId != id) return CallStatus::TransportFailed;
    if (PdfType(header) == MessageType::Error) return ReadErrorLocked(header, probe, error);
    if (PdfType(header) != MessageType::DescriptorResult ||
        header.payloadSize != sizeof(DescriptorResultPayload)) {
        error = L"PDF worker returned an invalid page descriptor.";
        return CallStatus::TransportFailed;
    }
    DescriptorResultPayload result{};
    if (!ReadExact(responseRead_.Get(), &result, sizeof(result), probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    descriptor.widthDip = result.widthDip;
    descriptor.heightDip = result.heightDip;
    return descriptor.Valid() ? CallStatus::Success : CallStatus::OperationFailed;
}

CallStatus PdfWorkerClient::RenderPreviewLocked(
    const std::wstring& path, std::uint32_t pageIndex, std::uint32_t maximumEdge,
    std::shared_ptr<DecodedImage>& image, std::wstring& error,
    const PdfCancellationProbe& probe, std::uint64_t generation) {
    image.reset();
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (!EnsureWorkerLocked(error, probe)) {
        if (error == L"已取消") return CallStatus::Cancelled;
        return DisabledByEnvironment() ? CallStatus::Disabled : CallStatus::TransportFailed;
    }
    PagePayload payload{};
    payload.pageIndex = pageIndex;
    payload.value = maximumEdge;
    payload.pathChars = static_cast<std::uint32_t>(path.size());
    const RequestId id = NextRequestIdLocked();
    const bool trace = fasticc::VerboseDiagnosticsEnabled();
    const std::int64_t requestStarted = trace ? PdfClientPhaseQueryPerformanceTicks() : 0;
    const bool requestSent = SendPathLocked(
        MessageType::RenderPreview, generation, payload, path, id, error, probe);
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
        ResetWorkerLocked();
        return cancelled ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    fasticc::ipc::MessageHeader header{};
    const bool headerRead = ReadHeader(responseRead_.Get(), header, generation, probe, error);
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
    if (PdfType(header) == MessageType::Error) return ReadErrorLocked(header, probe, error);
    if (PdfType(header) != MessageType::SurfaceReady ||
        header.payloadSize != sizeof(SurfaceReadyPayload)) {
        error = L"PDF worker returned an invalid surface.";
        return CallStatus::TransportFailed;
    }
    SurfaceReadyPayload result{};
    const bool payloadRead = ReadExact(responseRead_.Get(), &result, sizeof(result), probe, error);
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
            L" requestRoundtripMs=" +
                std::to_wstring(requestRoundtripMs) + L" ok=1");
    }
    const std::uint64_t expectedStride = static_cast<std::uint64_t>(result.width) * 4u;
    const std::uint64_t expectedBytes = static_cast<std::uint64_t>(result.rowStrideBytes) * result.height;
    if (result.width == 0u || result.height == 0u ||
        expectedStride > std::numeric_limits<std::uint32_t>::max() ||
        result.rowStrideBytes != static_cast<std::uint32_t>(expectedStride) ||
        expectedBytes == 0u || result.lease.byteSize != expectedBytes ||
        result.lease.handleType != HandleType::Win32FileMapping ||
        result.lease.handleValue == 0u || result.lease.resourceId != header.resourceId ||
        ValidateLease(result.lease) != ErrorCode::None) {
        error = L"PDF worker returned an invalid shared surface descriptor.";
        std::wstring releaseError;
        if (ValidateLease(result.lease) == ErrorCode::None &&
            result.lease.resourceId == header.resourceId &&
            !ReleaseResourceLocked(result.lease, releaseError)) {
            ResetWorkerLocked();
        } else if (ValidateLease(result.lease) != ErrorCode::None ||
                   result.lease.resourceId != header.resourceId) {
            ResetWorkerLocked();
        }
        return CallStatus::TransportFailed;
    }
    CpuSharedSurface shared;
    const std::int64_t mappingStarted = trace ? PdfClientPhaseQueryPerformanceTicks() : 0;
    const bool resourceAdopted = AdoptResourceLocked(header, result.lease, shared, error);
    const std::int64_t mappingDone = trace ? PdfClientPhaseQueryPerformanceTicks() : 0;
    if (!resourceAdopted) {
        if (trace) {
            const double mappingMs = PdfClientPhaseMilliseconds(mappingStarted, mappingDone);
            fasticc::AppendDiagnosticLogVerbose(L"PDF_PHASE",
                L"phase=client_mapping pageZero=" + std::to_wstring(pageIndex) +
                L" width=" + std::to_wstring(result.width) +
                L" height=" + std::to_wstring(result.height) +
                L" bytes=" + std::to_wstring(result.lease.byteSize) +
                L" mappingMs=" + std::to_wstring(mappingMs) + L" ok=0");
        }
        std::wstring releaseError;
        if (!ReleaseResourceLocked(result.lease, releaseError)) ResetWorkerLocked();
        return CallStatus::TransportFailed;
    }
    if (trace) {
        const double mappingMs = PdfClientPhaseMilliseconds(mappingStarted, mappingDone);
        fasticc::AppendDiagnosticLogVerbose(L"PDF_PHASE",
            L"phase=client_mapping pageZero=" + std::to_wstring(pageIndex) +
            L" width=" + std::to_wstring(result.width) +
            L" height=" + std::to_wstring(result.height) +
            L" bytes=" + std::to_wstring(result.lease.byteSize) +
            L" mappingMs=" + std::to_wstring(mappingMs) + L" ok=1");
    }
    auto decoded = std::make_shared<DecodedImage>();
    decoded->width = result.width;
    decoded->height = result.height;
    decoded->sourceWidth = result.width;
    decoded->sourceHeight = result.height;
    decoded->maximumDecodedEdge = std::max(result.width, result.height);
    decoded->displayProxy = true;
    const std::int64_t hostCopyStarted = trace ? PdfClientPhaseQueryPerformanceTicks() : 0;
    decoded->srgbPixels.resize(static_cast<std::size_t>(result.lease.byteSize));
    std::memcpy(decoded->srgbPixels.data(), shared.Data(), decoded->srgbPixels.size());
    const std::int64_t hostCopyDone = trace ? PdfClientPhaseQueryPerformanceTicks() : 0;
    if (trace) {
        const double hostCopyMs = PdfClientPhaseMilliseconds(hostCopyStarted, hostCopyDone);
        fasticc::AppendDiagnosticLogVerbose(L"PDF_PHASE",
            L"phase=client_hostcopy pageZero=" + std::to_wstring(pageIndex) +
            L" width=" + std::to_wstring(result.width) +
            L" height=" + std::to_wstring(result.height) +
            L" bytes=" + std::to_wstring(result.lease.byteSize) +
            L" hostCopyMs=" + std::to_wstring(hostCopyMs) + L" ok=1");
    }
    std::wstring releaseError;
    if (!ReleaseResourceLocked(result.lease, releaseError)) ResetWorkerLocked();
    image = std::move(decoded);
    return CallStatus::Success;
}

CallStatus PdfWorkerClient::RenderPngLocked(
    const std::wstring& path, std::uint32_t pageIndex, const std::wstring& outputPath,
    std::uint32_t targetDpi, std::wstring& error, const PdfCancellationProbe& probe,
    std::uint64_t generation, FileIdentityRecord* committedIdentity) {
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (!EnsureWorkerLocked(error, probe)) {
        if (error == L"已取消") return CallStatus::Cancelled;
        return DisabledByEnvironment() ? CallStatus::Disabled : CallStatus::TransportFailed;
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
    const RequestId id = NextRequestIdLocked();
    const std::wstring temporaryPath = outputPath + L".qiewer-pdf-worker-tmp-" +
        std::to_wstring(processId_) + L"-" + std::to_wstring(id);
    if (temporaryPath.size() > kMaxPathChars) {
        error = L"PDF worker export temporary path is too long.";
        return CallStatus::OperationFailed;
    }
    // Keep a cancellation observed before admission on the ordinary
    // pre-admission path.  Once header/payload writes begin, the result may
    // be publication-ambiguous and the send-failure branch records the final
    // path for inspection.
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (!SendHeaderLocked(MessageType::RenderPng, generation, static_cast<std::uint32_t>(bytes64), id, error, probe) ||
        !WriteExact(commandWrite_.Get(), &payload, sizeof(payload), error, probe) ||
        !WriteExact(commandWrite_.Get(), path.data(), static_cast<DWORD>(path.size() * sizeof(wchar_t)), error, probe) ||
        !WriteExact(commandWrite_.Get(), outputPath.data(), static_cast<DWORD>(outputPath.size() * sizeof(wchar_t)), error, probe)) {
        const bool cancelled = error == L"已取消";
        // A partial envelope leaves the worker's command stream unusable. Stop
        // that worker before recording the possible stage paths; otherwise it
        // can still create or rename a sibling after the request is reported.
        ResetWorkerLocked();
        PreservePdfExportTemporaryDiagnostic(outputPath, temporaryPath, error, true);
        return cancelled ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    FileIdentityRecord remoteIdentity{};
    const CallStatus status = ReadExportResultLocked(
        id, generation, probe, error, remoteIdentity);
    if (status == CallStatus::Success && committedIdentity) {
        *committedIdentity = remoteIdentity;
    }
    if (status != CallStatus::Success) {
        // ReadExact resets for cancellation/timeout; explicit reset here also
        // covers a broken pipe. A normal backend operation error keeps the
        // healthy worker/cache alive, while the unverified paths remain only
        // as diagnostics.
        if (status == CallStatus::Cancelled || status == CallStatus::TransportFailed)
            ResetWorkerLocked();
        PreservePdfExportTemporaryDiagnostic(
            outputPath, temporaryPath, error,
            status == CallStatus::Cancelled || status == CallStatus::TransportFailed);
    }
    return status;
}

CallStatus PdfWorkerClient::ExtractTextPagesLocked(
    const std::wstring& path, std::vector<std::wstring>& pages, std::wstring& error,
    const PdfCancellationProbe& probe, std::uint64_t generation) {
    pages.clear();
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (!EnsureWorkerLocked(error, probe)) {
        if (error == L"已取消") return CallStatus::Cancelled;
        return DisabledByEnvironment() ? CallStatus::Disabled : CallStatus::TransportFailed;
    }
    PathPayload payload{};
    payload.pathChars = static_cast<std::uint32_t>(path.size());
    const RequestId id = NextRequestIdLocked();
    if (!SendPathLocked(MessageType::ExtractTextPages, generation, payload, path, id, error, probe)) {
        const bool cancelled = error == L"已取消";
        ResetWorkerLocked();
        return cancelled ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    fasticc::ipc::MessageHeader header{};
    if (!ReadHeader(responseRead_.Get(), header, generation, probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (header.requestId != id) return CallStatus::TransportFailed;
    if (PdfType(header) == MessageType::Error) return ReadErrorLocked(header, probe, error);
    if (PdfType(header) != MessageType::BlobReady || header.payloadSize != sizeof(BlobReadyPayload)) {
        error = L"PDF worker returned an invalid text blob.";
        return CallStatus::TransportFailed;
    }
    BlobReadyPayload result{};
    if (!ReadExact(responseRead_.Get(), &result, sizeof(result), probe, error)) {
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
            !ReleaseResourceLocked(result.lease, releaseError)) {
            ResetWorkerLocked();
        } else if (ValidateLease(result.lease) != ErrorCode::None ||
                   result.lease.resourceId != header.resourceId) {
            ResetWorkerLocked();
        }
        return CallStatus::TransportFailed;
    }
    CpuSharedSurface shared;
    if (!AdoptResourceLocked(header, result.lease, shared, error)) {
        std::wstring releaseError;
        if (!ReleaseResourceLocked(result.lease, releaseError)) ResetWorkerLocked();
        return CallStatus::TransportFailed;
    }
    if (!ReadSerializedStrings(shared.Data(), shared.ByteSize(), result.itemCount, pages)) {
        error = L"PDF worker text shared resource is malformed.";
        std::wstring releaseError;
        if (!ReleaseResourceLocked(result.lease, releaseError)) ResetWorkerLocked();
        return CallStatus::TransportFailed;
    }
    std::wstring releaseError;
    if (!ReleaseResourceLocked(result.lease, releaseError)) ResetWorkerLocked();
    return CallStatus::Success;
}

CallStatus PdfWorkerClient::SearchTextLocked(
    const std::wstring& path, const std::wstring& query, PdfTextSearchReport& report,
    std::wstring& error, const PdfCancellationProbe& probe, std::uint64_t generation) {
    report = {};
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (!EnsureWorkerLocked(error, probe)) {
        if (error == L"已取消") return CallStatus::Cancelled;
        return DisabledByEnvironment() ? CallStatus::Disabled : CallStatus::TransportFailed;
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
    const RequestId id = NextRequestIdLocked();
    if (!SendHeaderLocked(MessageType::SearchText, generation, static_cast<std::uint32_t>(bytes64), id, error, probe) ||
        !WriteExact(commandWrite_.Get(), &payload, sizeof(payload), error, probe) ||
        !WriteExact(commandWrite_.Get(), path.data(), static_cast<DWORD>(path.size() * sizeof(wchar_t)), error, probe) ||
        !WriteExact(commandWrite_.Get(), query.data(), static_cast<DWORD>(query.size() * sizeof(wchar_t)), error, probe)) {
        const bool cancelled = error == L"已取消";
        ResetWorkerLocked();
        return cancelled ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    fasticc::ipc::MessageHeader header{};
    if (!ReadHeader(responseRead_.Get(), header, generation, probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (header.requestId != id) return CallStatus::TransportFailed;
    if (PdfType(header) == MessageType::Error) return ReadErrorLocked(header, probe, error);
    if (PdfType(header) != MessageType::SearchResult || header.payloadSize < sizeof(SearchResultPayload)) {
        error = L"PDF worker returned an invalid search result.";
        return CallStatus::TransportFailed;
    }
    SearchResultPayload result{};
    if (!ReadExact(responseRead_.Get(), &result, sizeof(result), probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    const std::uint32_t remaining = header.payloadSize - sizeof(result);
    std::vector<std::byte> bytes(remaining);
    if (remaining != 0u && !ReadExact(responseRead_.Get(), bytes.data(), remaining, probe, error)) {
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
    const std::wstring& path, bool& hasText, std::wstring& error,
    const PdfCancellationProbe& probe, std::uint64_t generation) {
    hasText = false;
    if (probe && probe()) {
        error = L"已取消";
        return CallStatus::Cancelled;
    }
    if (!EnsureWorkerLocked(error, probe)) {
        if (error == L"已取消") return CallStatus::Cancelled;
        return DisabledByEnvironment() ? CallStatus::Disabled : CallStatus::TransportFailed;
    }
    PathPayload payload{};
    payload.pathChars = static_cast<std::uint32_t>(path.size());
    const RequestId id = NextRequestIdLocked();
    if (!SendPathLocked(MessageType::HasText, generation, payload, path, id, error, probe)) {
        const bool cancelled = error == L"已取消";
        ResetWorkerLocked();
        return cancelled ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    fasticc::ipc::MessageHeader header{};
    if (!ReadHeader(responseRead_.Get(), header, generation, probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    if (header.requestId != id) return CallStatus::TransportFailed;
    if (PdfType(header) == MessageType::Error) return ReadErrorLocked(header, probe, error);
    if (PdfType(header) != MessageType::BoolResult || header.payloadSize != sizeof(BoolResultPayload)) {
        error = L"PDF worker returned an invalid text-layer result.";
        return CallStatus::TransportFailed;
    }
    BoolResultPayload result{};
    if (!ReadExact(responseRead_.Get(), &result, sizeof(result), probe, error)) {
        return error == L"已取消" ? CallStatus::Cancelled : CallStatus::TransportFailed;
    }
    hasText = result.value != 0u;
    return CallStatus::Success;
}

#define QIEWER_PDF_RETRY_CALL(expr) \
    do { \
        error.clear(); \
        CallStatus status = (expr); \
        if (status == CallStatus::TransportFailed) { \
            AppendWorkerExitDiagnosticLocked(error); \
            ResetWorkerLocked(); \
            error.clear(); \
            status = (expr); \
            if (status == CallStatus::TransportFailed) ResetWorkerLocked(); \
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
    std::lock_guard<std::mutex> lock(ioMutex_);
    error.clear();
    if (sessionLease) *sessionLease = 0u;
    // An obsolete queued open must not tear down a newer live session after
    // it finally acquires the transport lock.
    if (probe && probe()) return CallStatus::Cancelled;
    // A Host document open requests fresh metadata, including same-path return.
    // Reset the execution-local single document instead of retaining its stream.
    ResetWorkerLocked();
    CallStatus status = OpenLocked(path, pageCount, error, probe, generation);
    if (RetryableTransportFailureLocked(status, error)) {
        ResetWorkerLocked();
        status = OpenLocked(path, pageCount, error, probe, generation);
    }
    if (status == CallStatus::Success) {
        if (sessionLease) {
            do {
                ++sessionLeaseSerial_;
            } while (sessionLeaseSerial_ == 0u ||
                activeSessionLeases_.find(sessionLeaseSerial_) != activeSessionLeases_.end());
            activeSessionLeases_.insert(sessionLeaseSerial_);
            *sessionLease = sessionLeaseSerial_;
        }
    } else if (status == CallStatus::Cancelled || status == CallStatus::TransportFailed) {
        ResetWorkerLocked();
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
    std::lock_guard<std::mutex> lock(ioMutex_);
    // A late old wrapper retires only its own usage.  The worker transport is
    // reclaimed after the last real host wrapper, so an older release cannot
    // close a newer open or interrupt a still-live session.
    if (sessionLease != 0u && activeSessionLeases_.erase(sessionLease) != 0u &&
        activeSessionLeases_.empty()) {
        ResetWorkerLocked();
    }
}

CallStatus PdfWorkerClient::PageDescriptor(
    const std::wstring& path, std::uint32_t pageIndex, PdfPageDescriptor& descriptor,
    std::wstring& error, const PdfCancellationProbe& probe, std::uint64_t generation) {
    std::lock_guard<std::mutex> lock(ioMutex_);
    QIEWER_PDF_RETRY_CALL(PageDescriptorLocked(path, pageIndex, descriptor, error, probe, generation));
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
    std::lock_guard<std::mutex> lock(ioMutex_);
    QIEWER_PDF_RETRY_CALL(RenderPreviewLocked(path, pageIndex, maximumEdge, image, error, probe, generation));
}

CallStatus PdfWorkerClient::RenderPreview(
    const std::wstring& path, std::uint32_t pageIndex, std::uint32_t maximumEdge,
    std::shared_ptr<DecodedImage>& image, std::wstring& error,
    const std::atomic<bool>* cancel, std::uint64_t generation) {
    if (!cancel) return RenderPreview(path, pageIndex, maximumEdge, image, error, PdfCancellationProbe{}, generation);
    return RenderPreview(path, pageIndex, maximumEdge, image, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }), generation);
}

CallStatus PdfWorkerClient::RenderPng(
    const std::wstring& path, std::uint32_t pageIndex, const std::wstring& outputPath,
    std::uint32_t targetDpi, std::wstring& error, const PdfCancellationProbe& probe,
    std::uint64_t generation, FileIdentityRecord* committedIdentity) {
    std::lock_guard<std::mutex> lock(ioMutex_);
    // A lost export response is publication-ambiguous.  Do not replay a file
    // request automatically; the proxy treats TransportFailed as terminal for
    // export and preserves any unknown worker stages for diagnosis.
    error.clear();
    if (committedIdentity) *committedIdentity = {};
    const CallStatus status = RenderPngLocked(
        path, pageIndex, outputPath, targetDpi, error, probe, generation, committedIdentity);
    if (status == CallStatus::TransportFailed) {
        AppendWorkerExitDiagnosticLocked(error);
        ResetWorkerLocked();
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
    std::lock_guard<std::mutex> lock(ioMutex_);
    QIEWER_PDF_RETRY_CALL(ExtractTextPagesLocked(path, pages, error, probe, generation));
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
    std::lock_guard<std::mutex> lock(ioMutex_);
    QIEWER_PDF_RETRY_CALL(SearchTextLocked(path, query, report, error, probe, generation));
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
    std::lock_guard<std::mutex> lock(ioMutex_);
    QIEWER_PDF_RETRY_CALL(HasTextLocked(path, hasText, error, probe, generation));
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
    std::lock_guard<std::mutex> lock(ioMutex_);
    const bool workerWasAlive = WorkerAliveLocked();
    desiredCacheQuota_ = std::min(bytes, kMaximumRenderCacheQuota);
    if (!EnsureWorkerLocked(error)) return false;
    if (!workerWasAlive) return true;

    CacheQuotaPayload payload{};
    payload.bytes = desiredCacheQuota_;
    const RequestId id = NextRequestIdLocked();
    if (!SendHeaderLocked(MessageType::SetCacheQuota, 0u, sizeof(payload), id, error) ||
        !WriteExact(commandWrite_.Get(), &payload, sizeof(payload), error)) {
        ResetWorkerLocked();
        return false;
    }
    const CallStatus status = ReadResultLocked(id, 0u, nullptr, error);
    if (status != CallStatus::Success) {
        ResetWorkerLocked();
        return false;
    }
    return true;
}

bool PdfWorkerClient::CrashProbeForTest(std::wstring& error) {
    std::lock_guard<std::mutex> lock(ioMutex_);
    if (!EnsureWorkerLocked(error)) return false;
    const RequestId id = NextRequestIdLocked();
    if (!SendHeaderLocked(MessageType::CrashProbe, 0u, 0u, id, error)) {
        ResetWorkerLocked();
        return false;
    }
    fasticc::ipc::MessageHeader ignored{};
    const bool unexpectedlyReplied = ReadHeader(responseRead_.Get(), ignored, 0u, nullptr, error);
    if (unexpectedlyReplied) {
        error = L"PDF worker crash probe unexpectedly replied.";
        return false;
    }
    ResetWorkerLocked();
    return true;
}

std::uint32_t PdfWorkerClient::WorkerProcessIdForTest() const noexcept {
    std::lock_guard<std::mutex> lock(ioMutex_);
    return static_cast<std::uint32_t>(processId_);
}

std::uint64_t PdfWorkerClient::ResourceTransferAttemptsForTest() const noexcept {
    return resourceTransferAttempts_.load(std::memory_order_relaxed);
}

void PdfWorkerClient::Shutdown() noexcept {
    std::lock_guard<std::mutex> lock(ioMutex_);
    if (WorkerAliveLocked() && commandWrite_) {
        std::wstring ignored;
        const RequestId id = NextRequestIdLocked();
        if (SendHeaderLocked(MessageType::Shutdown, 0u, 0u, id, ignored)) {
            (void)ReadResultLocked(id, 0u, nullptr, ignored);
        }
    }
    ResetWorkerLocked();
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
std::uint64_t PdfWorkerClient::ResourceTransferAttemptsForTest() const noexcept { return 0u; }
}
#endif
