#pragma once

#include "model_worker_protocol.h"
#include "shared_surface_win.h"

#ifdef _WIN32

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace fasticc::ipc::model3d {

struct SurfaceReply final {
    SurfaceDescriptor surface{};
    ResourceLease lease{};
    std::uint64_t triangleCount = 0u;
    std::uint64_t quadCount = 0u;
    std::uint64_t ngonCount = 0u;
    std::uint64_t sourceBytes = 0u;
    UniqueWinHandle transferredHandle{};
};

class ModelWorkerClient final {
public:
    ModelWorkerClient() = default;
    ~ModelWorkerClient() { Shutdown(); }

    ModelWorkerClient(const ModelWorkerClient&) = delete;
    ModelWorkerClient& operator=(const ModelWorkerClient&) = delete;

    bool LoadModel(
        const std::wstring& path,
        std::uint64_t generation,
        std::uint32_t width,
        std::uint32_t height,
        bool stageOnly,
        SurfaceReply* surface,
        std::wstring& error) {
        std::lock_guard<std::mutex> lock(ioMutex_);
        if (!EnsureWorkerLocked(error)) return false;
        LoadModelPayload payload{};
        payload.width = width;
        payload.height = height;
        payload.pathChars = static_cast<std::uint32_t>(path.size());
        payload.stageOnly = stageOnly ? 1u : 0u;
        if (payload.pathChars == 0u || payload.pathChars > kMaxPathChars) {
            error = L"3D worker: invalid model path.";
            return false;
        }
        const RequestId requestId = NextRequestIdLocked();
        if (!SendPathMessageLocked(MessageType::LoadModel, generation, payload, path, requestId, error)) {
            AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
            return false;
        }
        const ResponseOutcome outcome = stageOnly
            ? ReadResultLocked(generation, requestId, error)
            : ReadSurfaceLocked(generation, requestId, surface, error);
        if (outcome != ResponseOutcome::Success && NeedsWorkerReset(outcome)) {
            if (NeedsWorkerExitDiagnostic(outcome)) AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
        }
        return outcome == ResponseOutcome::Success;
    }

    // Resize runs on the Host's existing coalescing worker, never on the UI thread.
    // The request carries the host-owned generation; the worker returns a new
    // shared-surface lease and leaves the old host lease untouched until the
    // bridge commits that reply.
    bool ResizeModel(
        std::uint64_t generation,
        std::uint32_t width,
        std::uint32_t height,
        SurfaceReply& surface,
        std::wstring& error) {
        std::lock_guard<std::mutex> lock(ioMutex_);
        if (width == 0u || height == 0u ||
            width > kMaxSurfaceEdge || height > kMaxSurfaceEdge) {
            error = L"3D worker: invalid resize dimensions.";
            return false;
        }
        if (!EnsureWorkerLocked(error)) return false;
        ResizePayload payload{};
        payload.width = width;
        payload.height = height;
        const RequestId requestId = NextRequestIdLocked();
        if (!SendHeaderLocked(MessageType::Resize, generation, sizeof(payload), requestId, error) ||
            !WriteExact(commandWrite_.Get(), &payload, sizeof(payload), error)) {
            AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
            return false;
        }
        const ResponseOutcome outcome = ReadSurfaceLocked(generation, requestId, &surface, error);
        if (outcome != ResponseOutcome::Success && NeedsWorkerReset(outcome)) {
            if (NeedsWorkerExitDiagnostic(outcome)) AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
        }
        return outcome == ResponseOutcome::Success;
    }

    bool ActivateStagedModel(std::uint64_t generation, SurfaceReply& surface, std::wstring& error) {
        std::lock_guard<std::mutex> lock(ioMutex_);
        if (!EnsureWorkerLocked(error)) return false;
        const RequestId requestId = NextRequestIdLocked();
        if (!SendHeaderLocked(MessageType::ActivateStagedModel, generation, 0u, requestId, error)) {
            AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
            return false;
        }
        const ResponseOutcome outcome = ReadSurfaceLocked(generation, requestId, &surface, error);
        if (outcome != ResponseOutcome::Success && NeedsWorkerReset(outcome)) {
            if (NeedsWorkerExitDiagnostic(outcome)) AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
        }
        return outcome == ResponseOutcome::Success;
    }

    bool SetEnvironment(
        const std::wstring& path,
        std::uint64_t generation,
        bool explicitPath,
        std::wstring& error) {
        std::lock_guard<std::mutex> lock(ioMutex_);
        if (!EnsureWorkerLocked(error)) return false;
        EnvironmentPayload payload{};
        payload.pathChars = static_cast<std::uint32_t>(path.size());
        payload.explicitPath = explicitPath ? 1u : 0u;
        if (payload.pathChars == 0u || payload.pathChars > kMaxPathChars) {
            error = L"3D worker: invalid environment path.";
            return false;
        }
        const RequestId requestId = NextRequestIdLocked();
        if (!SendPathMessageLocked(MessageType::Environment, generation, payload, path, requestId, error)) {
            AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
            return false;
        }
        const ResponseOutcome outcome = ReadResultLocked(generation, requestId, error);
        if (outcome != ResponseOutcome::Success && NeedsWorkerReset(outcome)) {
            if (NeedsWorkerExitDiagnostic(outcome)) AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
        }
        return outcome == ResponseOutcome::Success;
    }

    bool TryControl(ControlCommand command, std::uint64_t generation, float x = 0.0f,
                    float y = 0.0f, bool* busy = nullptr) noexcept {
        std::unique_lock<std::mutex> lock(ioMutex_, std::try_to_lock);
        if (busy) *busy = !lock.owns_lock();
        if (!lock.owns_lock() || !WorkerAliveLocked()) return false;
        ControlPayload payload{};
        payload.command = command;
        payload.x = x;
        payload.y = y;
        std::wstring ignored;
        const RequestId requestId = NextRequestIdLocked();
        const bool ok = SendHeaderLocked(MessageType::Control, generation, sizeof(payload), requestId, ignored) &&
                        WriteExact(commandWrite_.Get(), &payload, sizeof(payload), ignored);
        if (!ok) ResetWorkerLocked();
        return ok;
    }

    void ReleaseScene(std::uint64_t generation) noexcept {
        std::unique_lock<std::mutex> lock(ioMutex_, std::try_to_lock);
        if (!lock.owns_lock() || !WorkerAliveLocked()) return;
        std::wstring ignored;
        if (!SendHeaderLocked(MessageType::ReleaseScene, generation, 0u, NextRequestIdLocked(), ignored)) {
            ResetWorkerLocked();
        }
    }

    void ResetForNavigation() noexcept {
        std::lock_guard<std::mutex> lock(ioMutex_);
        ResetWorkerLocked();
    }

    void Shutdown() noexcept {
        std::lock_guard<std::mutex> lock(ioMutex_);
        if (WorkerAliveLocked()) {
            std::wstring ignored;
            SendHeaderLocked(MessageType::Shutdown, 0u, 0u, NextRequestIdLocked(), ignored);
        }
        ResetWorkerLocked();
    }

    DWORD WorkerProcessId() const noexcept {
        std::lock_guard<std::mutex> lock(ioMutex_);
        return processId_;
    }

    bool WorkerAlive() const noexcept {
        std::lock_guard<std::mutex> lock(ioMutex_);
        return WorkerAliveLocked();
    }

private:
    enum class ResponseOutcome : std::uint8_t {
        Success,
        DomainError,
        TransportFailure,
        ProtocolFailure,
    };

    static bool NeedsWorkerReset(ResponseOutcome outcome) noexcept {
        return outcome == ResponseOutcome::TransportFailure ||
               outcome == ResponseOutcome::ProtocolFailure;
    }

    static bool NeedsWorkerExitDiagnostic(ResponseOutcome outcome) noexcept {
        return outcome == ResponseOutcome::TransportFailure;
    }

    template <typename FixedPayload>
    bool SendPathMessageLocked(
        MessageType type,
        std::uint64_t generation,
        const FixedPayload& payload,
        const std::wstring& path,
        RequestId requestId,
        std::wstring& error) {
        const std::uint64_t pathBytes64 = static_cast<std::uint64_t>(path.size()) * sizeof(wchar_t);
        const std::uint64_t payloadBytes64 = sizeof(FixedPayload) + pathBytes64;
        if (payloadBytes64 > kMaxControlPayloadBytes) {
            error = L"3D worker: control payload is too large.";
            return false;
        }
        const auto payloadBytes = static_cast<std::uint32_t>(payloadBytes64);
        if (!SendHeaderLocked(type, generation, payloadBytes, requestId, error)) return false;
        if (!WriteExact(commandWrite_.Get(), &payload, sizeof(payload), error)) return false;
        return path.empty() || WriteExact(commandWrite_.Get(), path.data(), static_cast<DWORD>(pathBytes64), error);
    }

    bool EnsureWorkerLocked(std::wstring& error) {
        if (WorkerAliveLocked()) return true;
        ResetWorkerLocked();
        return LaunchLocked(error);
    }

    bool WorkerAliveLocked() const noexcept {
        return process_ && WaitForSingleObject(process_.Get(), 0u) == WAIT_TIMEOUT;
    }

    void AppendWorkerExitDiagnosticLocked(std::wstring& error) const noexcept {
        if (!process_) return;
        if (WaitForSingleObject(process_.Get(), 250u) != WAIT_OBJECT_0) return;
        DWORD exitCode = STILL_ACTIVE;
        if (!GetExitCodeProcess(process_.Get(), &exitCode) || exitCode == STILL_ACTIVE) return;
        try {
            error += L" Worker exit code: " + std::to_wstring(static_cast<std::uint64_t>(exitCode)) + L".";
        } catch (...) {
        }
    }

    static std::wstring WorkerExecutablePath() {
        std::wstring buffer(32768u, L'\0');
        const DWORD count = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (count == 0u || count >= buffer.size()) return {};
        buffer.resize(count);
        const std::size_t slash = buffer.find_last_of(L"\\/");
        if (slash == std::wstring::npos) return L"QiewerModelWorker.exe";
        buffer.resize(slash + 1u);
        buffer += L"QiewerModelWorker.exe";
        return buffer;
    }

    bool LaunchLocked(std::wstring& error) {
        const std::wstring workerPath = WorkerExecutablePath();
        if (workerPath.empty() || GetFileAttributesW(workerPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
            error = L"3D worker executable is missing.";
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
            error = L"3D worker: failed to create control pipes.";
            return false;
        }
        UniqueWinHandle commandRead(commandReadRaw);
        UniqueWinHandle commandWrite(commandWriteRaw);
        UniqueWinHandle responseRead(responseReadRaw);
        UniqueWinHandle responseWrite(responseWriteRaw);
        SetHandleInformation(commandWrite.Get(), HANDLE_FLAG_INHERIT, 0u);
        SetHandleInformation(responseRead.Get(), HANDLE_FLAG_INHERIT, 0u);

        UniqueWinHandle parentProcess(OpenProcess(PROCESS_DUP_HANDLE | SYNCHRONIZE, FALSE, GetCurrentProcessId()));
        if (!parentProcess || !SetHandleInformation(parentProcess.Get(), HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT)) {
            error = L"3D worker: failed to create parent handle.";
            return false;
        }

        SIZE_T attributeBytes = 0u;
        InitializeProcThreadAttributeList(nullptr, 1u, 0u, &attributeBytes);
        if (attributeBytes == 0u) {
            error = L"3D worker: failed to size process attributes.";
            return false;
        }
        std::vector<std::byte> attributeStorage(attributeBytes);
        auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeStorage.data());
        if (!InitializeProcThreadAttributeList(attributes, 1u, 0u, &attributeBytes)) {
            error = L"3D worker: failed to initialize process attributes.";
            return false;
        }
        struct AttributeGuard final {
            LPPROC_THREAD_ATTRIBUTE_LIST value = nullptr;
            ~AttributeGuard() { if (value) DeleteProcThreadAttributeList(value); }
        } attributeGuard{attributes};
        HANDLE inherited[] = {commandRead.Get(), responseWrite.Get(), parentProcess.Get()};
        if (!UpdateProcThreadAttribute(
                attributes, 0u, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                inherited, sizeof(inherited), nullptr, nullptr)) {
            error = L"3D worker: failed to restrict inherited handles.";
            return false;
        }

        std::wstring commandLine = L"\"" + workerPath + L"\" --qiewer-model-worker " +
            std::to_wstring(reinterpret_cast<std::uintptr_t>(commandRead.Get())) + L" " +
            std::to_wstring(reinterpret_cast<std::uintptr_t>(responseWrite.Get())) + L" " +
            std::to_wstring(reinterpret_cast<std::uintptr_t>(parentProcess.Get()));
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
            error = L"3D worker: CreateProcess failed.";
            return false;
        }
        UniqueWinHandle process(processInfo.hProcess);
        UniqueWinHandle thread(processInfo.hThread);

        UniqueWinHandle job(CreateJobObjectW(nullptr, nullptr));
        if (!job) {
            TerminateProcess(process.Get(), 0xE001u);
            error = L"3D worker: failed to create crash-cleanup job.";
            return false;
        }
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job.Get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)) ||
            !AssignProcessToJobObject(job.Get(), process.Get())) {
            TerminateProcess(process.Get(), 0xE002u);
            error = L"3D worker: failed to bind crash-cleanup job.";
            return false;
        }

        commandRead.Reset();
        responseWrite.Reset();
        parentProcess.Reset();
        commandWrite_ = std::move(commandWrite);
        responseRead_ = std::move(responseRead);
        process_ = std::move(process);
        job_ = std::move(job);
        processId_ = processInfo.dwProcessId;
        return true;
    }

    RequestId NextRequestIdLocked() noexcept {
        ++requestId_;
        if (requestId_ == 0u) ++requestId_;
        return requestId_;
    }

    bool SendHeaderLocked(
        MessageType type,
        std::uint64_t generation,
        std::uint32_t payloadSize,
        RequestId requestId,
        std::wstring& error) {
        fasticc::ipc::MessageHeader header{};
        header.version = kModelProtocolVersion;
        header.type = WireType(type);
        header.payloadSize = payloadSize;
        header.requestId = requestId;
        header.generation = fasticc::GenerationTag(generation);
        return WriteExact(commandWrite_.Get(), &header, sizeof(header), error);
    }

    static bool IsKnownStatus(Status status) noexcept {
        switch (status) {
        case Status::Ok:
        case Status::InvalidMessage:
        case Status::InvalidPayload:
        case Status::InvalidPath:
        case Status::LoadFailed:
        case Status::NoStagedModel:
        case Status::RenderFailed:
        case Status::SharedSurfaceFailed:
        case Status::HandleTransferFailed:
        case Status::Cancelled:
        case Status::InternalError:
            return true;
        default:
            return false;
        }
    }

    ResponseOutcome ReadResultLocked(
        std::uint64_t generation,
        RequestId requestId,
        std::wstring& error) {
        fasticc::ipc::MessageHeader header{};
        if (!ReadExact(responseRead_.Get(), &header, sizeof(header), error)) {
            return ResponseOutcome::TransportFailure;
        }
        const auto headerError = model3d::ValidateHeader(header);
        if (headerError != ErrorCode::None || header.requestId != requestId ||
            header.generation.Value() != generation) {
            error = L"3D worker: invalid or stale result envelope.";
            return ResponseOutcome::ProtocolFailure;
        }
        const MessageType type = ModelType(header);
        if (type != MessageType::Result && type != MessageType::Error) {
            error = L"3D worker: unexpected result type.";
            return ResponseOutcome::ProtocolFailure;
        }
        if (header.payloadSize < sizeof(ResultPayload) || header.payloadSize > kMaxControlPayloadBytes) {
            error = L"3D worker: invalid result payload.";
            return ResponseOutcome::ProtocolFailure;
        }
        ResultPayload result{};
        if (!ReadExact(responseRead_.Get(), &result, sizeof(result), error)) {
            return ResponseOutcome::TransportFailure;
        }
        const std::uint64_t messageBytes64 = static_cast<std::uint64_t>(result.messageChars) * sizeof(wchar_t);
        if (!IsKnownStatus(result.status) || result.messageChars > kMaxErrorChars ||
            sizeof(result) + messageBytes64 != header.payloadSize) {
            error = L"3D worker: invalid error text payload.";
            return ResponseOutcome::ProtocolFailure;
        }
        std::wstring message(result.messageChars, L'\0');
        if (!message.empty() &&
            !ReadExact(responseRead_.Get(), message.data(), static_cast<DWORD>(messageBytes64), error)) {
            return ResponseOutcome::TransportFailure;
        }
        if ((type == MessageType::Error && result.status == Status::Ok) ||
            (type == MessageType::Result && result.status != Status::Ok)) {
            error = L"3D worker: inconsistent result status.";
            return ResponseOutcome::ProtocolFailure;
        }
        if (result.status != Status::Ok) {
            error = message.empty() ? L"3D worker request failed." : std::move(message);
            return ResponseOutcome::DomainError;
        }
        return ResponseOutcome::Success;
    }

    static bool IsValidTransferredHandle(HANDLE transferred) noexcept {
        DWORD flags = 0u;
#ifdef _MSC_VER
        // Invalid local handles can raise STATUS_INVALID_HANDLE under Windows
        // diagnostics/debugging instead of returning ERROR_INVALID_HANDLE.
        // Convert only that status into the existing protocol rejection; never
        // adopt/close an unvalidated numeric payload or hide other exceptions.
        __try {
            return GetHandleInformation(transferred, &flags) != FALSE;
        } __except (GetExceptionCode() == 0xC0000008u
                ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
            SetLastError(ERROR_INVALID_HANDLE);
            return false;
        }
#else
        return GetHandleInformation(transferred, &flags) != FALSE;
#endif
    }

    ResponseOutcome ReadSurfaceLocked(
        std::uint64_t generation,
        RequestId requestId,
        SurfaceReply* surface,
        std::wstring& error) {
        if (!surface) {
            error = L"3D worker: missing surface receiver.";
            return ResponseOutcome::ProtocolFailure;
        }
        fasticc::ipc::MessageHeader header{};
        if (!ReadExact(responseRead_.Get(), &header, sizeof(header), error)) {
            return ResponseOutcome::TransportFailure;
        }
        const auto headerError = model3d::ValidateHeader(header);
        if (headerError != ErrorCode::None || header.requestId != requestId ||
            header.generation.Value() != generation) {
            error = L"3D worker: invalid or stale surface envelope.";
            return ResponseOutcome::ProtocolFailure;
        }
        if (ModelType(header) == MessageType::Error) {
            if (header.payloadSize < sizeof(ResultPayload)) {
                error = L"3D worker: malformed error response.";
                return ResponseOutcome::ProtocolFailure;
            }
            ResultPayload result{};
            if (!ReadExact(responseRead_.Get(), &result, sizeof(result), error)) {
                return ResponseOutcome::TransportFailure;
            }
            const std::uint32_t textBytes = header.payloadSize - static_cast<std::uint32_t>(sizeof(result));
            if (!IsKnownStatus(result.status) || result.status == Status::Ok ||
                textBytes % sizeof(wchar_t) != 0u || textBytes / sizeof(wchar_t) > kMaxErrorChars ||
                result.messageChars != textBytes / sizeof(wchar_t)) {
                error = L"3D worker: malformed error text.";
                return ResponseOutcome::ProtocolFailure;
            }
            std::wstring message(textBytes / sizeof(wchar_t), L'\0');
            if (textBytes && !ReadExact(responseRead_.Get(), message.data(), textBytes, error)) {
                return ResponseOutcome::TransportFailure;
            }
            error = message.empty() ? L"3D worker surface request failed." : std::move(message);
            return ResponseOutcome::DomainError;
        }
        if (ModelType(header) != MessageType::SurfaceReady || header.payloadSize != sizeof(SurfaceReadyPayload)) {
            error = L"3D worker: unexpected surface response.";
            return ResponseOutcome::ProtocolFailure;
        }
        SurfaceReadyPayload payload{};
        if (!ReadExact(responseRead_.Get(), &payload, sizeof(payload), error)) {
            return ResponseOutcome::TransportFailure;
        }
        const auto validation = ValidateSurfacePayload(payload, header.payloadSize);
        if (validation != ErrorCode::None) {
            error = L"3D worker: invalid shared-surface descriptor.";
            return ResponseOutcome::ProtocolFailure;
        }
        HANDLE transferred = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(payload.lease.handleValue));
        if (transferred == nullptr || transferred == INVALID_HANDLE_VALUE) {
            error = L"3D worker: invalid transferred surface handle.";
            return ResponseOutcome::ProtocolFailure;
        }
        if (!IsValidTransferredHandle(transferred)) {
            error = L"3D worker: transferred surface handle is not valid in this client process.";
            return ResponseOutcome::ProtocolFailure;
        }
        surface->surface = payload.surface;
        surface->lease = payload.lease;
        surface->triangleCount = payload.triangleCount;
        surface->quadCount = payload.quadCount;
        surface->ngonCount = payload.ngonCount;
        surface->sourceBytes = payload.sourceBytes;
        surface->transferredHandle.Reset(transferred);
        return ResponseOutcome::Success;
    }

    static bool WriteExact(HANDLE handle, const void* data, DWORD bytes, std::wstring& error) noexcept {
        const auto* cursor = static_cast<const std::byte*>(data);
        DWORD remaining = bytes;
        while (remaining != 0u) {
            DWORD written = 0u;
            if (!WriteFile(handle, cursor, remaining, &written, nullptr) || written == 0u) {
                const DWORD code = GetLastError();
                error = L"3D worker pipe write failed (" + std::to_wstring(code) + L").";
                return false;
            }
            cursor += written;
            remaining -= written;
        }
        return true;
    }

    static bool ReadExact(HANDLE handle, void* data, DWORD bytes, std::wstring& error) noexcept {
        auto* cursor = static_cast<std::byte*>(data);
        DWORD remaining = bytes;
        while (remaining != 0u) {
            DWORD read = 0u;
            if (!ReadFile(handle, cursor, remaining, &read, nullptr) || read == 0u) {
                const DWORD code = GetLastError();
                error = L"3D worker pipe read failed (" + std::to_wstring(code) + L").";
                return false;
            }
            cursor += read;
            remaining -= read;
        }
        return true;
    }

    void ResetWorkerLocked() noexcept {
        commandWrite_.Reset();
        responseRead_.Reset();
        // Closing a kill-on-close job terminates a still-running child.  This is
        // also the host-crash cleanup path: Windows closes the parent's job handle.
        job_.Reset();
        if (process_ && WaitForSingleObject(process_.Get(), 2000u) == WAIT_TIMEOUT) {
            TerminateProcess(process_.Get(), 0xE003u);
            WaitForSingleObject(process_.Get(), 2000u);
        }
        process_.Reset();
        processId_ = 0u;
    }

    mutable std::mutex ioMutex_;
    UniqueWinHandle commandWrite_{};
    UniqueWinHandle responseRead_{};
    UniqueWinHandle process_{};
    UniqueWinHandle job_{};
    RequestId requestId_ = 0u;
    DWORD processId_ = 0u;
};

} // namespace fasticc::ipc::model3d

#endif // _WIN32
