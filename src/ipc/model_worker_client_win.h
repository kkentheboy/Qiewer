#pragma once

#include "isolated_process_launch.h"
#include "model_worker_protocol.h"
#include "overlapped_pipe_win.h"
#include "shared_surface_win.h"

#ifdef _WIN32

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <functional>
#include <limits>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace fasticc::ipc::model3d {

enum class Browse2DTransportOutcome : std::uint8_t {
    Completed = 0,
    DomainError,
    Disabled,
    WorkerExecutableMissing,
    TransportFailed,
    Cancelled,
};

struct Browse2DReply final {
    Browse2DPayloadKind kind = Browse2DPayloadKind::HdrHalfRgba;
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::uint32_t sourceWidth = 0u;
    std::uint32_t sourceHeight = 0u;
    bool explicitEquirectangular = false;
    bool suggestedEquirectangular = false;
    std::wstring formatLabel;
    std::vector<std::uint16_t> hdrRgba16;
    std::vector<std::uint8_t> textureBytes;
};

struct SurfaceReply final {
    SurfaceDescriptor surface{};
    ResourceLease lease{};
    std::uint64_t triangleCount = 0u;
    std::uint64_t quadCount = 0u;
    std::uint64_t ngonCount = 0u;
    std::uint64_t sourceBytes = 0u;
    std::uint64_t originalTriangleCount = 0u;
    std::uint32_t maxTextureEdge = 0u;
    std::uint32_t materialCount = 0u;
    std::uint32_t uvChartCount = 0u;
    std::uint32_t bakedTextureEdge = 0u;
    std::uint8_t hasAnyTexture = 0u;
    std::uint8_t textureChannelMask = 0u;
    std::uint8_t hasAlphaMaterial = 0u;
    std::uint8_t activeVariant = 0u;
    std::uint8_t hasOptimizedVariant = 0u;
    std::uint8_t skippedUvAndBake = 0u;
    std::uint8_t hasOriginalMaterial = 0u;
    std::uint8_t materialPreset = 0u;
    UniqueWinHandle transferredHandle{};
};

class ModelWorkerClient final {
public:
    static constexpr DWORD kConnectTimeoutMs = 10000u;
    static constexpr DWORD kControlTimeoutMs = 15000u;
    static constexpr DWORD kLoadTimeoutMs = 60000u;
    static constexpr DWORD kOptimizeTimeoutMs = 300000u;

    explicit ModelWorkerClient(bool browse2dOnly = false)
        : browse2dOnly_(browse2dOnly),
          cancelEvent_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~ModelWorkerClient() { Shutdown(); }

    ModelWorkerClient(const ModelWorkerClient&) = delete;
    ModelWorkerClient& operator=(const ModelWorkerClient&) = delete;

    static bool EnabledForBrowse2D() noexcept {
        wchar_t buffer[16]{};
        const DWORD length = GetEnvironmentVariableW(L"QIEWER_MODEL_2D_WORKER", buffer, 16u);
        if (length == 0u) {
            return true;
        }
        if (length >= 16u) {
            return true;
        }
        return std::wcscmp(buffer, L"0") != 0;
    }

    static bool WorkerExecutableAvailable() noexcept {
        const std::wstring workerPath = WorkerExecutablePath();
        return !workerPath.empty() && GetFileAttributesW(workerPath.c_str()) != INVALID_FILE_ATTRIBUTES;
    }

    Browse2DTransportOutcome DecodeBrowse2D(
        const std::wstring& path,
        std::uint64_t generation,
        Browse2DReply& outReply,
        std::wstring& error,
        const std::function<bool()>& shouldCancel = {}) {
        return DecodeBrowse2DInternal(path, generation, 0u, false, outReply, error, shouldCancel);
    }

    Browse2DTransportOutcome DecodeBrowse2DBounded(
        const std::wstring& path,
        std::uint64_t generation,
        std::uint32_t maximumEdge,
        Browse2DReply& outReply,
        std::wstring& error,
        const std::function<bool()>& shouldCancel = {}) {
        return DecodeBrowse2DInternal(path, generation, maximumEdge, true, outReply, error, shouldCancel);
    }

    // Lock-free wake for any blocked overlapped pipe operation. Safe to call on
    // the UI thread during navigation without contending for ioMutex_.
    void CancelPendingIo() noexcept {
        if (cancelEvent_) SetEvent(cancelEvent_.Get());
    }

    bool LoadModel(
        const std::wstring& path,
        std::uint64_t generation,
        std::uint32_t width,
        std::uint32_t height,
        bool stageOnly,
        SurfaceReply* surface,
        std::wstring& error,
        const std::function<bool()>& shouldCancel = {}) {
        std::lock_guard<std::mutex> lock(ioMutex_);
        if (shouldCancel && shouldCancel()) {
            error = L"3D worker: model request cancelled.";
            return false;
        }
        LoadModelPayload payload{};
        payload.width = width;
        payload.height = height;
        payload.pathChars = static_cast<std::uint32_t>(path.size());
        payload.stageOnly = stageOnly ? 1u : 0u;
        if (payload.pathChars == 0u || payload.pathChars > kMaxPathChars) {
            error = L"3D worker: invalid model path.";
            return false;
        }

        // Allow at most one transparent relaunch if the previous idle worker exited cleanly (exit code 0).
        for (int attempt = 0; attempt < 2; ++attempt) {
            ResetCancelEventLocked();
            if (shouldCancel && shouldCancel()) {
                error = L"3D worker: model request cancelled.";
                return false;
            }
            if (!EnsureWorkerLocked(error, shouldCancel)) return false;
            const RequestId requestId = NextRequestIdLocked();
            if (!SendPathMessageLocked(
                    MessageType::LoadModel, generation, payload, path, requestId,
                    kControlTimeoutMs, shouldCancel, error)) {
                const bool cancelledNow = IsCancelledLocked(shouldCancel);
                const bool cleanIdleExit = attempt == 0 && !cancelledNow && IsCleanIdleWorkerExitLocked();
                if (!cleanIdleExit) AppendWorkerExitDiagnosticLocked(error);
                ResetWorkerLocked();
                if (cleanIdleExit) {
                    error.clear();
                    continue;
                }
                return false;
            }
            const ResponseOutcome outcome = stageOnly
                ? ReadResultLocked(generation, requestId, kLoadTimeoutMs, shouldCancel, error)
                : ReadSurfaceLocked(generation, requestId, surface, kLoadTimeoutMs, shouldCancel, error);
            if (outcome == ResponseOutcome::Success) return true;
            if (outcome == ResponseOutcome::TransportFailure) {
                const bool cancelledNow = IsCancelledLocked(shouldCancel);
                const bool cleanIdleExit = attempt == 0 && !cancelledNow && IsCleanIdleWorkerExitLocked();
                if (!cleanIdleExit) AppendWorkerExitDiagnosticLocked(error);
                ResetWorkerLocked();
                if (cleanIdleExit) {
                    error.clear();
                    continue;
                }
                return false;
            }
            if (NeedsWorkerReset(outcome)) {
                if (NeedsWorkerExitDiagnostic(outcome)) AppendWorkerExitDiagnosticLocked(error);
                ResetWorkerLocked();
            }
            return false;
        }
        return false;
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
        std::wstring& error,
        const std::function<bool()>& shouldCancel = {}) {
        std::lock_guard<std::mutex> lock(ioMutex_);
        if (width == 0u || height == 0u ||
            width > kMaxSurfaceEdge || height > kMaxSurfaceEdge) {
            error = L"3D worker: invalid resize dimensions.";
            return false;
        }
        if (shouldCancel && shouldCancel()) {
            error = L"3D worker: resize cancelled.";
            return false;
        }
        ResetCancelEventLocked();
        if (!EnsureWorkerLocked(error, shouldCancel)) return false;
        ResizePayload payload{};
        payload.width = width;
        payload.height = height;
        const RequestId requestId = NextRequestIdLocked();
        if (!SendHeaderLocked(
                MessageType::Resize, generation, sizeof(payload), requestId,
                kControlTimeoutMs, shouldCancel, error) ||
            !WriteExactLocked(&payload, sizeof(payload), kControlTimeoutMs, shouldCancel, error)) {
            AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
            return false;
        }
        const ResponseOutcome outcome =
            ReadSurfaceLocked(generation, requestId, &surface, kControlTimeoutMs, shouldCancel, error);
        if (outcome != ResponseOutcome::Success && NeedsWorkerReset(outcome)) {
            if (NeedsWorkerExitDiagnostic(outcome)) AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
        }
        return outcome == ResponseOutcome::Success;
    }

    bool ActivateStagedModel(
        std::uint64_t generation,
        SurfaceReply& surface,
        std::wstring& error,
        const std::function<bool()>& shouldCancel = {}) {
        std::lock_guard<std::mutex> lock(ioMutex_);
        if (shouldCancel && shouldCancel()) {
            error = L"3D worker: activation cancelled.";
            return false;
        }
        ResetCancelEventLocked();
        if (!EnsureWorkerLocked(error, shouldCancel)) return false;
        const RequestId requestId = NextRequestIdLocked();
        if (!SendHeaderLocked(
                MessageType::ActivateStagedModel, generation, 0u, requestId,
                kControlTimeoutMs, shouldCancel, error)) {
            AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
            return false;
        }
        const ResponseOutcome outcome =
            ReadSurfaceLocked(generation, requestId, &surface, kLoadTimeoutMs, shouldCancel, error);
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
        std::wstring& error,
        const std::function<bool()>& shouldCancel = {}) {
        std::lock_guard<std::mutex> lock(ioMutex_);
        if (shouldCancel && shouldCancel()) {
            error = L"3D worker: environment request cancelled.";
            return false;
        }
        ResetCancelEventLocked();
        if (!EnsureWorkerLocked(error, shouldCancel)) return false;
        EnvironmentPayload payload{};
        payload.pathChars = static_cast<std::uint32_t>(path.size());
        payload.explicitPath = explicitPath ? 1u : 0u;
        if (payload.pathChars == 0u || payload.pathChars > kMaxPathChars) {
            error = L"3D worker: invalid environment path.";
            return false;
        }
        const RequestId requestId = NextRequestIdLocked();
        if (!SendPathMessageLocked(
                MessageType::Environment, generation, payload, path, requestId,
                kControlTimeoutMs, shouldCancel, error)) {
            AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
            return false;
        }
        const ResponseOutcome outcome =
            ReadResultLocked(generation, requestId, kLoadTimeoutMs, shouldCancel, error);
        if (outcome != ResponseOutcome::Success && NeedsWorkerReset(outcome)) {
            if (NeedsWorkerExitDiagnostic(outcome)) AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
        }
        return outcome == ResponseOutcome::Success;
    }

    bool OptimizeModel(
        std::uint64_t generation,
        const OptimizeModelPayload& payload,
        SurfaceReply& surface,
        std::wstring& error,
        const std::function<bool()>& shouldCancel = {}) {
        std::lock_guard<std::mutex> lock(ioMutex_);
        if (shouldCancel && shouldCancel()) {
            error = L"模型优化已取消。";
            return false;
        }
        ResetCancelEventLocked();
        if (!WorkerAliveLocked() || !pipe_) {
            error = L"3D 模型工作进程未就绪。";
            return false;
        }
        const RequestId requestId = NextRequestIdLocked();
        if (!SendHeaderLocked(
                MessageType::OptimizeModel, generation, sizeof(payload), requestId,
                kControlTimeoutMs, shouldCancel, error) ||
            !WriteExactLocked(&payload, sizeof(payload), kControlTimeoutMs, shouldCancel, error)) {
            AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
            return false;
        }
        const ResponseOutcome outcome =
            ReadSurfaceLocked(generation, requestId, &surface, kOptimizeTimeoutMs, shouldCancel, error);
        if (outcome != ResponseOutcome::Success && NeedsWorkerReset(outcome)) {
            if (NeedsWorkerExitDiagnostic(outcome)) AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
        }
        return outcome == ResponseOutcome::Success;
    }

    bool SwitchModelVariant(
        std::uint64_t generation,
        bool showOptimized,
        SurfaceReply& surface,
        std::wstring& error,
        const std::function<bool()>& shouldCancel = {}) {
        std::lock_guard<std::mutex> lock(ioMutex_);
        if (shouldCancel && shouldCancel()) {
            error = L"视图切换已取消。";
            return false;
        }
        ResetCancelEventLocked();
        if (!WorkerAliveLocked() || !pipe_) {
            error = L"3D 模型工作进程未就绪。";
            return false;
        }
        SwitchModelVariantPayload payload{};
        payload.variant = showOptimized ? 1u : 0u;
        const RequestId requestId = NextRequestIdLocked();
        if (!SendHeaderLocked(
                MessageType::SwitchModelVariant, generation, sizeof(payload), requestId,
                kControlTimeoutMs, shouldCancel, error) ||
            !WriteExactLocked(&payload, sizeof(payload), kControlTimeoutMs, shouldCancel, error)) {
            AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
            return false;
        }
        const ResponseOutcome outcome =
            ReadSurfaceLocked(generation, requestId, &surface, kLoadTimeoutMs, shouldCancel, error);
        if (outcome != ResponseOutcome::Success && NeedsWorkerReset(outcome)) {
            if (NeedsWorkerExitDiagnostic(outcome)) AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
        }
        return outcome == ResponseOutcome::Success;
    }

    bool ExportOptimizedModel(
        std::uint64_t generation,
        const std::wstring& outputPath,
        std::uint8_t format,
        std::wstring& error,
        const std::function<bool()>& shouldCancel = {}) {
        std::lock_guard<std::mutex> lock(ioMutex_);
        if (shouldCancel && shouldCancel()) {
            error = L"导出已取消。";
            return false;
        }
        ResetCancelEventLocked();
        if (!WorkerAliveLocked() || !pipe_) {
            error = L"3D 模型工作进程未就绪。";
            return false;
        }
        ExportOptimizedModelPayload payload{};
        payload.pathChars = static_cast<std::uint32_t>(outputPath.size());
        payload.format = format;
        if (payload.pathChars == 0u || payload.pathChars > kMaxPathChars) {
            error = L"导出路径无效。";
            return false;
        }
        const RequestId requestId = NextRequestIdLocked();
        if (!SendPathMessageLocked(
                MessageType::ExportOptimizedModel, generation, payload, outputPath, requestId,
                kControlTimeoutMs, shouldCancel, error)) {
            AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
            return false;
        }
        const ResponseOutcome outcome =
            ReadResultLocked(generation, requestId, kOptimizeTimeoutMs, shouldCancel, error);
        if (outcome != ResponseOutcome::Success && NeedsWorkerReset(outcome)) {
            if (NeedsWorkerExitDiagnostic(outcome)) AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
        }
        return outcome == ResponseOutcome::Success;
    }

    bool SetModelMaterialPreset(std::uint64_t generation, std::uint8_t preset,
        SurfaceReply& surface, std::wstring& error, const std::function<bool()>& shouldCancel = {}) {
        std::lock_guard<std::mutex> lock(ioMutex_);
        if (preset > 6u || (shouldCancel && shouldCancel())) return false;
        ResetCancelEventLocked();
        if (!WorkerAliveLocked() || !pipe_) {
            error = L"3D 模型工作进程未就绪。";
            return false;
        }
        ModelMaterialPresetPayload payload{};
        payload.preset = preset;
        const RequestId requestId = NextRequestIdLocked();
        if (!SendHeaderLocked(MessageType::SetModelMaterialPreset, generation, sizeof(payload), requestId,
                kControlTimeoutMs, shouldCancel, error) ||
            !WriteExactLocked(&payload, sizeof(payload), kControlTimeoutMs, shouldCancel, error)) {
            AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
            return false;
        }
        const ResponseOutcome outcome = ReadSurfaceLocked(
            generation, requestId, &surface, kControlTimeoutMs, shouldCancel, error);
        if (outcome == ResponseOutcome::Success && surface.materialPreset != preset) {
            error = L"3D worker acknowledged a different material preset.";
            ResetWorkerLocked();
            return false;
        }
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
        ResetCancelEventLocked();
        ControlPayload payload{};
        payload.command = command;
        payload.x = x;
        payload.y = y;
        std::wstring ignored;
        const RequestId requestId = NextRequestIdLocked();
        const bool ok =
            SendHeaderLocked(MessageType::Control, generation, sizeof(payload), requestId, 2000u, {}, ignored) &&
            WriteExactLocked(&payload, sizeof(payload), 2000u, {}, ignored);
        if (!ok) ResetWorkerLocked();
        return ok;
    }

    void ReleaseScene(std::uint64_t generation) noexcept {
        std::unique_lock<std::mutex> lock(ioMutex_, std::try_to_lock);
        if (!lock.owns_lock() || !WorkerAliveLocked()) return;
        ResetCancelEventLocked();
        std::wstring ignored;
        if (!SendHeaderLocked(MessageType::ReleaseScene, generation, 0u, NextRequestIdLocked(), 1000u, {}, ignored)) {
            ResetWorkerLocked();
        }
    }

    // Non-blocking warm navigation cleanup: if the transport is idle, sends
    // ReleaseScene to reclaim scene buffers while keeping D3D11/shaders warm.
    // If an I/O is currently in flight, signals cancelEvent_ so the worker
    // thread aborts in milliseconds without blocking the UI thread.
    bool TryReleaseSceneWarmOrCancel(std::uint64_t generation) noexcept {
        std::unique_lock<std::mutex> lock(ioMutex_, std::try_to_lock);
        if (!lock.owns_lock()) {
            CancelPendingIo();
            return false;
        }
        if (!WorkerAliveLocked()) {
            ResetWorkerLocked();
            return true;
        }
        ResetCancelEventLocked();
        std::wstring ignored;
        if (!SendHeaderLocked(MessageType::ReleaseScene, generation, 0u, NextRequestIdLocked(), 500u, {}, ignored)) {
            ResetWorkerLocked();
            return false;
        }
        return true;
    }

    void ResetForNavigation() noexcept {
        CancelPendingIo();
        std::lock_guard<std::mutex> lock(ioMutex_);
        ResetWorkerLocked();
    }

    void Shutdown() noexcept {
        CancelPendingIo();
        std::lock_guard<std::mutex> lock(ioMutex_);
        if (WorkerAliveLocked()) {
            ResetCancelEventLocked();
            std::wstring ignored;
            SendHeaderLocked(MessageType::Shutdown, 0u, 0u, NextRequestIdLocked(), 500u, {}, ignored);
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

    void ResetCancelEventLocked() noexcept {
        if (cancelEvent_) ResetEvent(cancelEvent_.Get());
    }

    template <typename FixedPayload>
    bool SendPathMessageLocked(
        MessageType type,
        std::uint64_t generation,
        const FixedPayload& payload,
        const std::wstring& path,
        RequestId requestId,
        DWORD timeoutMs,
        const std::function<bool()>& shouldCancel,
        std::wstring& error) {
        const std::uint64_t pathBytes64 = static_cast<std::uint64_t>(path.size()) * sizeof(wchar_t);
        const std::uint64_t payloadBytes64 = sizeof(FixedPayload) + pathBytes64;
        if (payloadBytes64 > kMaxControlPayloadBytes) {
            error = L"3D worker: control payload is too large.";
            return false;
        }
        const auto payloadBytes = static_cast<std::uint32_t>(payloadBytes64);
        if (!SendHeaderLocked(type, generation, payloadBytes, requestId, timeoutMs, shouldCancel, error)) return false;
        if (!WriteExactLocked(&payload, sizeof(payload), timeoutMs, shouldCancel, error)) return false;
        return path.empty() ||
               WriteExactLocked(path.data(), static_cast<DWORD>(pathBytes64), timeoutMs, shouldCancel, error);
    }

    bool EnsureWorkerLocked(std::wstring& error, const std::function<bool()>& shouldCancel = {}) {
        if (WorkerAliveLocked() && pipe_) return true;
        ResetWorkerLocked();
        if (shouldCancel && shouldCancel()) {
            error = L"3D worker: launch cancelled.";
            return false;
        }
        ResetCancelEventLocked();
        return LaunchLocked(error, shouldCancel);
    }

    bool WorkerAliveLocked() const noexcept {
        return process_ && WaitForSingleObject(process_.Get(), 0u) == WAIT_TIMEOUT;
    }

    bool IsCancelledLocked(const std::function<bool()>& shouldCancel) const noexcept {
        return (cancelEvent_ && WaitForSingleObject(cancelEvent_.Get(), 0u) == WAIT_OBJECT_0) ||
               (shouldCancel && shouldCancel());
    }

    bool IsCleanIdleWorkerExitLocked() const noexcept {
        if (!process_) return false;
        if (WaitForSingleObject(process_.Get(), 100u) != WAIT_OBJECT_0) return false;
        DWORD exitCode = STILL_ACTIVE;
        return GetExitCodeProcess(process_.Get(), &exitCode) && exitCode == 0u;
    }

    void AppendWorkerExitDiagnosticLocked(std::wstring& error) const noexcept {
        if (!process_) return;
        if (WaitForSingleObject(process_.Get(), 100u) != WAIT_OBJECT_0) return;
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

    bool LaunchLocked(std::wstring& error, const std::function<bool()>& shouldCancel = {}) {
        const std::wstring workerPath = WorkerExecutablePath();
        if (workerPath.empty() || GetFileAttributesW(workerPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
            error = L"3D worker executable is missing.";
            return false;
        }

        const std::wstring pipeName = fasticc::ipc::pipe::MakeUniquePipeName(browse2dOnly_ ? L"model2d" : L"model");
        UniqueWinHandle serverPipe;
        DWORD pipeErr = ERROR_SUCCESS;
        if (!fasticc::ipc::pipe::CreateServerPipe(pipeName, serverPipe, 65536u, &pipeErr)) {
            error = L"3D worker: failed to create overlapped named pipe (" + std::to_wstring(pipeErr) + L").";
            return false;
        }

        UniqueWinHandle connectEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!connectEvent) {
            error = L"3D worker: failed to create pipe connect event.";
            return false;
        }
        OVERLAPPED connectOv{};
        connectOv.hEvent = connectEvent.Get();
        bool connectPending = false;
        if (!fasticc::ipc::pipe::StartServerConnect(serverPipe.Get(), connectOv, connectPending, &pipeErr)) {
            error = L"3D worker: ConnectNamedPipe failed (" + std::to_wstring(pipeErr) + L").";
            return false;
        }

        // Protocol v1.3: zero inherited handles and no parent PROCESS_DUP_HANDLE
        // given to the untrusted 3D worker.
        fasticc::ipc::BoundedProcessLaunchOptions launchOptions{};
        launchOptions.applicationPath = workerPath.c_str();
        launchOptions.commandLine = L"\"" + workerPath + L"\" --qiewer-model-worker --pipe \"" + pipeName + L"\"" +
            (browse2dOnly_ ? L" --browse2d-only" : L"");
        launchOptions.inheritedHandles = nullptr;
        launchOptions.inheritedHandleCount = 0u;
        launchOptions.priorityClass = NORMAL_PRIORITY_CLASS;
        launchOptions.enableEcoQos = false;
        launchOptions.jobLimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        launchOptions.activeProcessLimit = 1u;
        launchOptions.processMemoryLimitBytes = fasticc::ipc::kModelWorkerMemoryLimitBytes;
        launchOptions.requireJobObject = true;

        fasticc::ipc::BoundedProcessHandles launched{};
        DWORD launchError = ERROR_SUCCESS;
        if (!fasticc::ipc::LaunchBoundedChildProcess(launchOptions, launched, &launchError)) {
            if (connectPending) fasticc::ipc::pipe::CancelAndDrainOverlapped(serverPipe.Get(), connectOv);
            error = L"3D worker: CreateProcess/Job launch failed (" + std::to_wstring(launchError) + L").";
            return false;
        }
        UniqueWinHandle process(launched.process);
        UniqueWinHandle thread(launched.thread);
        UniqueWinHandle job(launched.job);

        if (connectPending) {
            DWORD waitErr = ERROR_SUCCESS;
            const auto status = fasticc::ipc::pipe::WaitServerConnect(
                serverPipe.Get(), connectOv, kConnectTimeoutMs,
                process.Get(), cancelEvent_.Get(), shouldCancel, &waitErr);
            if (status != fasticc::ipc::pipe::IoStatus::Ok) {
                job.Reset();
                if (WaitForSingleObject(process.Get(), 300u) == WAIT_TIMEOUT) {
                    TerminateProcess(process.Get(), 0xE004u);
                    WaitForSingleObject(process.Get(), 500u);
                }
                error = status == fasticc::ipc::pipe::IoStatus::Cancelled
                    ? L"3D worker: launch cancelled."
                    : (status == fasticc::ipc::pipe::IoStatus::Timeout
                        ? L"3D worker: pipe connect timed out."
                        : L"3D worker: pipe connect failed (" + std::to_wstring(waitErr) + L").");
                return false;
            }
        }

        pipe_ = std::move(serverPipe);
        process_ = std::move(process);
        job_ = std::move(job);
        processId_ = launched.processId;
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
        DWORD timeoutMs,
        const std::function<bool()>& shouldCancel,
        std::wstring& error) {
        fasticc::ipc::MessageHeader header{};
        header.version = kModelProtocolVersion;
        header.type = WireType(type);
        header.payloadSize = payloadSize;
        header.requestId = requestId;
        header.generation = fasticc::GenerationTag(generation);
        return WriteExactLocked(&header, sizeof(header), timeoutMs, shouldCancel, error);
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
        DWORD timeoutMs,
        const std::function<bool()>& shouldCancel,
        std::wstring& error) {
        fasticc::ipc::MessageHeader header{};
        if (!ReadExactLocked(&header, sizeof(header), timeoutMs, shouldCancel, error)) {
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
        if (!ReadExactLocked(&result, sizeof(result), timeoutMs, shouldCancel, error)) {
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
            !ReadExactLocked(message.data(), static_cast<DWORD>(messageBytes64), timeoutMs, shouldCancel, error)) {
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

    ResponseOutcome ReadSurfaceLocked(
        std::uint64_t generation,
        RequestId requestId,
        SurfaceReply* surface,
        DWORD timeoutMs,
        const std::function<bool()>& shouldCancel,
        std::wstring& error) {
        if (!surface) {
            error = L"3D worker: missing surface receiver.";
            return ResponseOutcome::ProtocolFailure;
        }
        fasticc::ipc::MessageHeader header{};
        if (!ReadExactLocked(&header, sizeof(header), timeoutMs, shouldCancel, error)) {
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
            if (!ReadExactLocked(&result, sizeof(result), timeoutMs, shouldCancel, error)) {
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
            if (textBytes && !ReadExactLocked(message.data(), textBytes, timeoutMs, shouldCancel, error)) {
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
        if (!ReadExactLocked(&payload, sizeof(payload), timeoutMs, shouldCancel, error)) {
            return ResponseOutcome::TransportFailure;
        }
        const auto validation = ValidateSurfacePayload(payload, header.payloadSize);
        if (validation != ErrorCode::None) {
            error = L"3D worker: invalid shared-surface descriptor.";
            return ResponseOutcome::ProtocolFailure;
        }
        HANDLE workerHandle = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(payload.lease.handleValue));
        if (workerHandle == nullptr || workerHandle == INVALID_HANDLE_VALUE || !process_) {
            error = L"3D worker: invalid worker surface handle.";
            return ResponseOutcome::ProtocolFailure;
        }
        if ((cancelEvent_ && WaitForSingleObject(cancelEvent_.Get(), 0u) == WAIT_OBJECT_0) ||
            (shouldCancel && shouldCancel())) {
            error = L"3D worker: surface adoption cancelled.";
            return ResponseOutcome::TransportFailure;
        }
        // Protocol v1.3 pull model: host pulls the validated DXGI shared handle
        // from the worker process instead of granting the child PROCESS_DUP_HANDLE.
        HANDLE localHandle = nullptr;
        if (!DuplicateHandle(
                process_.Get(), workerHandle, GetCurrentProcess(), &localHandle,
                0u, FALSE, DUPLICATE_SAME_ACCESS) || !localHandle) {
            error = L"3D worker: failed to pull shared surface handle from worker (" +
                    std::to_wstring(GetLastError()) + L").";
            return ResponseOutcome::ProtocolFailure;
        }
        surface->surface = payload.surface;
        surface->lease = payload.lease;
        surface->triangleCount = payload.triangleCount;
        surface->quadCount = payload.quadCount;
        surface->ngonCount = payload.ngonCount;
        surface->sourceBytes = payload.sourceBytes;
        surface->originalTriangleCount = payload.originalTriangleCount;
        surface->maxTextureEdge = payload.maxTextureEdge;
        surface->materialCount = payload.materialCount;
        surface->uvChartCount = payload.uvChartCount;
        surface->bakedTextureEdge = payload.bakedTextureEdge;
        surface->hasAnyTexture = payload.hasAnyTexture;
        surface->textureChannelMask = payload.textureChannelMask;
        surface->hasAlphaMaterial = payload.hasAlphaMaterial;
        surface->activeVariant = payload.activeVariant;
        surface->hasOptimizedVariant = payload.hasOptimizedVariant;
        surface->skippedUvAndBake = payload.skippedUvAndBake;
        surface->hasOriginalMaterial = payload.hasOriginalMaterial;
        surface->materialPreset = payload.materialPreset;
        surface->transferredHandle.Reset(localHandle);
        return ResponseOutcome::Success;
    }

    bool WriteExactLocked(
        const void* data,
        DWORD bytes,
        DWORD timeoutMs,
        const std::function<bool()>& shouldCancel,
        std::wstring& error) noexcept {
        if (!pipe_) {
            error = L"3D worker pipe is closed.";
            return false;
        }
        DWORD code = ERROR_SUCCESS;
        const auto status = fasticc::ipc::pipe::WriteExactOverlapped(
            pipe_.Get(), data, bytes, timeoutMs,
            process_.Get(), cancelEvent_.Get(), shouldCancel, &code);
        if (status == fasticc::ipc::pipe::IoStatus::Ok) return true;
        if (status == fasticc::ipc::pipe::IoStatus::Cancelled) {
            error = L"3D worker pipe write cancelled.";
        } else if (status == fasticc::ipc::pipe::IoStatus::Timeout) {
            error = L"3D worker pipe write timed out.";
        } else if (status == fasticc::ipc::pipe::IoStatus::PeerExited) {
            error = L"3D worker exited during pipe write.";
        } else {
            error = L"3D worker pipe write failed (" + std::to_wstring(code) + L").";
        }
        return false;
    }

    bool ReadExactLocked(
        void* data,
        DWORD bytes,
        DWORD timeoutMs,
        const std::function<bool()>& shouldCancel,
        std::wstring& error) noexcept {
        if (!pipe_) {
            error = L"3D worker pipe is closed.";
            return false;
        }
        DWORD code = ERROR_SUCCESS;
        const auto status = fasticc::ipc::pipe::ReadExactOverlapped(
            pipe_.Get(), data, bytes, timeoutMs,
            process_.Get(), cancelEvent_.Get(), shouldCancel, &code);
        if (status == fasticc::ipc::pipe::IoStatus::Ok) return true;
        if (status == fasticc::ipc::pipe::IoStatus::Cancelled) {
            error = L"3D worker pipe read cancelled.";
        } else if (status == fasticc::ipc::pipe::IoStatus::Timeout) {
            error = L"3D worker pipe read timed out.";
        } else if (status == fasticc::ipc::pipe::IoStatus::PeerExited) {
            error = L"3D worker exited during pipe read.";
        } else {
            error = L"3D worker pipe read failed (" + std::to_wstring(code) + L").";
        }
        return false;
    }

    void ResetWorkerLocked() noexcept {
        if (cancelEvent_) SetEvent(cancelEvent_.Get());
        pipe_.Reset();
        // Closing a kill-on-close job terminates a still-running child.  This is
        // also the host-crash cleanup path: Windows closes the parent's job handle.
        job_.Reset();
        if (process_ && WaitForSingleObject(process_.Get(), 300u) == WAIT_TIMEOUT) {
            TerminateProcess(process_.Get(), 0xE003u);
            WaitForSingleObject(process_.Get(), 500u);
        }
        process_.Reset();
        processId_ = 0u;
    }

    Browse2DTransportOutcome DecodeBrowse2DInternal(
        const std::wstring& path,
        std::uint64_t generation,
        std::uint32_t maximumEdge,
        bool bounded,
        Browse2DReply& outReply,
        std::wstring& error,
        const std::function<bool()>& shouldCancel) {
        outReply = {};
        if (shouldCancel && shouldCancel()) {
            error = L"3D worker: 2D decode cancelled.";
            return Browse2DTransportOutcome::Cancelled;
        }
        if (!EnabledForBrowse2D()) {
            error = L"3D worker: 2D isolation disabled by QIEWER_MODEL_2D_WORKER.";
            return Browse2DTransportOutcome::Disabled;
        }
        if (!WorkerExecutableAvailable()) {
            error = L"3D worker executable is missing.";
            return Browse2DTransportOutcome::WorkerExecutableMissing;
        }

        std::lock_guard<std::mutex> lock(ioMutex_);
        DecodeBrowse2DPayload req{};
        req.maximumEdge = maximumEdge;
        req.pathChars = static_cast<std::uint32_t>(path.size());
        req.bounded = bounded ? 1u : 0u;

        // Allow at most one transparent relaunch if the previous idle worker exited cleanly (exit code 0).
        fasticc::ipc::MessageHeader header{};
        RequestId requestId = 0u;
        bool receivedHeader = false;
        for (int attempt = 0; attempt < 2; ++attempt) {
            ResetCancelEventLocked();
            if (shouldCancel && shouldCancel()) {
                error = L"3D worker: 2D decode cancelled.";
                return Browse2DTransportOutcome::Cancelled;
            }
            if (!EnsureWorkerLocked(error, shouldCancel)) {
                const bool cancelledNow = IsCancelledLocked(shouldCancel);
                ResetWorkerLocked();
                return cancelledNow
                    ? Browse2DTransportOutcome::Cancelled
                    : Browse2DTransportOutcome::TransportFailed;
            }
            ResetCancelEventLocked();

            requestId = NextRequestIdLocked();
            if (!SendPathMessageLocked(
                    MessageType::DecodeBrowse2D, generation, req, path, requestId,
                    kLoadTimeoutMs, shouldCancel, error)) {
                const bool cancelledNow = IsCancelledLocked(shouldCancel);
                const bool cleanIdleExit = attempt == 0 && !cancelledNow && IsCleanIdleWorkerExitLocked();
                if (!cleanIdleExit) AppendWorkerExitDiagnosticLocked(error);
                ResetWorkerLocked();
                if (cleanIdleExit) {
                    error.clear();
                    continue;
                }
                return cancelledNow
                    ? Browse2DTransportOutcome::Cancelled
                    : Browse2DTransportOutcome::TransportFailed;
            }

            if (!ReadExactLocked(&header, sizeof(header), kLoadTimeoutMs, shouldCancel, error)) {
                const bool cancelledNow = IsCancelledLocked(shouldCancel);
                const bool cleanIdleExit = attempt == 0 && !cancelledNow && IsCleanIdleWorkerExitLocked();
                if (!cleanIdleExit) AppendWorkerExitDiagnosticLocked(error);
                ResetWorkerLocked();
                if (cleanIdleExit) {
                    error.clear();
                    continue;
                }
                return cancelledNow
                    ? Browse2DTransportOutcome::Cancelled
                    : Browse2DTransportOutcome::TransportFailed;
            }
            receivedHeader = true;
            break;
        }
        if (!receivedHeader) {
            return Browse2DTransportOutcome::TransportFailed;
        }

        const auto headerError = model3d::ValidateHeader(header);
        if (headerError != ErrorCode::None || header.requestId != requestId ||
            header.generation.Value() != generation) {
            error = L"3D worker: invalid or stale 2D decode envelope.";
            ResetWorkerLocked();
            return Browse2DTransportOutcome::TransportFailed;
        }

        if (ModelType(header) == MessageType::Error) {
            if (header.payloadSize < sizeof(ResultPayload)) {
                error = L"3D worker: malformed 2D decode error response.";
                ResetWorkerLocked();
                return Browse2DTransportOutcome::TransportFailed;
            }
            ResultPayload result{};
            if (!ReadExactLocked(&result, sizeof(result), kLoadTimeoutMs, shouldCancel, error)) {
                const bool cancelledNow = shouldCancel && shouldCancel();
                ResetWorkerLocked();
                return cancelledNow
                    ? Browse2DTransportOutcome::Cancelled
                    : Browse2DTransportOutcome::TransportFailed;
            }
            const std::uint32_t textBytes = header.payloadSize - static_cast<std::uint32_t>(sizeof(result));
            if (!IsKnownStatus(result.status) || result.status == Status::Ok ||
                textBytes % sizeof(wchar_t) != 0u || textBytes / sizeof(wchar_t) > kMaxErrorChars ||
                result.messageChars != textBytes / sizeof(wchar_t)) {
                error = L"3D worker: malformed 2D decode error text.";
                ResetWorkerLocked();
                return Browse2DTransportOutcome::TransportFailed;
            }
            std::wstring message(textBytes / sizeof(wchar_t), L'\0');
            if (textBytes && !ReadExactLocked(message.data(), textBytes, kLoadTimeoutMs, shouldCancel, error)) {
                const bool cancelledNow = shouldCancel && shouldCancel();
                ResetWorkerLocked();
                return cancelledNow
                    ? Browse2DTransportOutcome::Cancelled
                    : Browse2DTransportOutcome::TransportFailed;
            }
            error = message.empty() ? L"3D worker: 2D decode failed." : std::move(message);
            return Browse2DTransportOutcome::DomainError;
        }

        if (ModelType(header) != MessageType::DecodeBrowse2DReady ||
            header.payloadSize != sizeof(DecodeBrowse2DReadyPayload)) {
            error = L"3D worker: unexpected 2D decode response.";
            ResetWorkerLocked();
            return Browse2DTransportOutcome::TransportFailed;
        }

        DecodeBrowse2DReadyPayload payload{};
        if (!ReadExactLocked(&payload, sizeof(payload), kLoadTimeoutMs, shouldCancel, error)) {
            const bool cancelledNow = shouldCancel && shouldCancel();
            AppendWorkerExitDiagnosticLocked(error);
            ResetWorkerLocked();
            return cancelledNow
                ? Browse2DTransportOutcome::Cancelled
                : Browse2DTransportOutcome::TransportFailed;
        }

        if (ValidateDecodeBrowse2DReadyPayload(payload, header.payloadSize) != ErrorCode::None) {
            error = L"3D worker: invalid 2D shared-buffer descriptor.";
            ResetWorkerLocked();
            return Browse2DTransportOutcome::TransportFailed;
        }

        if ((cancelEvent_ && WaitForSingleObject(cancelEvent_.Get(), 0u) == WAIT_OBJECT_0) ||
            (shouldCancel && shouldCancel())) {
            error = L"3D worker: 2D decode cancelled before handle adoption.";
            SendReleaseBrowse2DResourceLocked(payload.lease);
            return Browse2DTransportOutcome::Cancelled;
        }

        HANDLE workerHandle = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(payload.lease.handleValue));
        if (workerHandle == nullptr || workerHandle == INVALID_HANDLE_VALUE || !process_) {
            error = L"3D worker: invalid worker 2D shared-buffer handle.";
            ResetWorkerLocked();
            return Browse2DTransportOutcome::TransportFailed;
        }

        HANDLE localHandle = nullptr;
        if (!DuplicateHandle(
                process_.Get(), workerHandle, GetCurrentProcess(), &localHandle,
                0u, FALSE, DUPLICATE_SAME_ACCESS) || !localHandle) {
            error = L"3D worker: failed to pull 2D shared-buffer handle (" +
                    std::to_wstring(GetLastError()) + L").";
            ResetWorkerLocked();
            return Browse2DTransportOutcome::TransportFailed;
        }

        fasticc::ipc::CpuSharedSurface surface =
            fasticc::ipc::CpuSharedSurface::OpenInherited(localHandle, payload.lease.byteSize);
        if (!surface.IsValid()) {
            CloseHandle(localHandle);
            error = L"3D worker: failed to map 2D shared buffer.";
            if (!SendReleaseBrowse2DResourceLocked(payload.lease)) {
                ResetWorkerLocked();
            }
            return Browse2DTransportOutcome::TransportFailed;
        }

        outReply.kind = payload.kind;
        outReply.width = payload.width;
        outReply.height = payload.height;
        outReply.sourceWidth = payload.sourceWidth;
        outReply.sourceHeight = payload.sourceHeight;
        outReply.explicitEquirectangular = payload.explicitEquirectangular != 0u;
        outReply.suggestedEquirectangular = payload.suggestedEquirectangular != 0u;
        const std::size_t labelLen = ::wcsnlen(payload.formatLabel, 32u);
        outReply.formatLabel.assign(payload.formatLabel, labelLen);

        if (payload.kind == Browse2DPayloadKind::HdrHalfRgba) {
            const std::size_t halfCount = static_cast<std::size_t>(payload.dataBytes) / sizeof(std::uint16_t);
            outReply.hdrRgba16.resize(halfCount);
            std::memcpy(outReply.hdrRgba16.data(), surface.Data(), payload.dataBytes);
        } else {
            outReply.textureBytes.resize(payload.dataBytes);
            std::memcpy(outReply.textureBytes.data(), surface.Data(), payload.dataBytes);
        }

        surface.Reset();
        if (!SendReleaseBrowse2DResourceLocked(payload.lease)) {
            ResetWorkerLocked();
        }
        return Browse2DTransportOutcome::Completed;
    }

    bool SendReleaseBrowse2DResourceLocked(const ResourceLease& lease) noexcept {
        ReleaseBrowse2DResourcePayload payload{};
        payload.resourceId = lease.resourceId;
        payload.leaseId = lease.leaseId;
        std::wstring ignored;
        return SendHeaderLocked(
                   MessageType::ReleaseBrowse2DResource, 0u, sizeof(payload),
                   NextRequestIdLocked(), 1000u, {}, ignored) &&
               WriteExactLocked(&payload, sizeof(payload), 1000u, {}, ignored);
    }

    bool browse2dOnly_ = false;
    mutable std::mutex ioMutex_;
    UniqueWinHandle cancelEvent_{};
    UniqueWinHandle pipe_{};
    UniqueWinHandle process_{};
    UniqueWinHandle job_{};
    RequestId requestId_ = 0u;
    DWORD processId_ = 0u;
};

} // namespace fasticc::ipc::model3d

#endif // _WIN32
