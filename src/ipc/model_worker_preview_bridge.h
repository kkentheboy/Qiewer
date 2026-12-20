#pragma once

#include "model_worker_client_win.h"
#include "../resource_budget.h"

#include "qiewer_preview_bridge.h"

#include <Windows.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fasticc::ipc::model3d {

// Compatibility adapter used by AdvancedPreviewHost.  The existing host stays
// the sole path/generation/queue/presentation authority.  Only Model3D work is
// redirected to QiewerModelWorker; all other preview modes delegate unchanged.
class ModelWorkerPreviewBridge final {
    struct ResizeRequest final {
        unsigned width = 0u;
        unsigned height = 0u;
        std::uint64_t generation = 0u;
        std::uint64_t serial = 0u;
    };

    struct ResizeResult final {
        SurfaceReply reply{};
        std::uint64_t generation = 0u;
        std::uint64_t serial = 0u;
    };

public:
    struct ModelInfo {
        qiewer::preview::ModelFaceCounts sourceFaces{};
        std::uint64_t sourceBytes = 0u;
        float focalLengthMm = qiewer::preview::D3D11PreviewRenderer::kDefaultModelFocalLengthMm;
        qiewer::preview::ModelShadingMode shadingMode = qiewer::preview::ModelShadingMode::Original;
        std::uint16_t shadingAngleDeg = qiewer::preview::kDefaultModelShadingAngleDeg;
        bool shadingAvailable = false;
        bool hasOriginalMaterial = false;
        qiewer::preview::ModelMaterialPreset materialPreset = qiewer::preview::ModelMaterialPreset::Gray;
    };

    ModelInfo CurrentModelInfo() const {
        std::lock_guard<std::mutex> lock(externalMutex_);
        return currentModelInfo_;
    }

    bool SetModelMaterialPreview(qiewer::preview::ModelMaterialPreset preset,
        std::uint64_t generation, std::wstring& error, const std::function<bool()>& cancelled) {
        if (!externalActive_.load(std::memory_order_acquire) ||
            currentGeneration_.load(std::memory_order_acquire) != generation ||
            !qiewer::preview::IsValidModelMaterialPreset(preset) || (cancelled && cancelled())) return false;
        SurfaceReply reply;
        if (!client_.SetModelMaterialPreset(generation, static_cast<std::uint8_t>(preset), reply, error, cancelled)) return false;
        std::unique_lock<std::mutex> lock(externalMutex_);
        if (!externalActive_.load(std::memory_order_acquire) ||
            currentGeneration_.load(std::memory_order_acquire) != generation || (cancelled && cancelled())) {
            // The acknowledged texture is already at key=1, but belongs to a
            // retired scene and must never be presented. Drop the transport's
            // producer before this executor accepts the next same-size load.
            lock.unlock();
            client_.ResetForNavigation();
            return false;
        }
        currentModelInfo_.hasOriginalMaterial = reply.hasOriginalMaterial != 0u;
        currentModelInfo_.materialPreset = static_cast<qiewer::preview::ModelMaterialPreset>(reply.materialPreset);
        // A resize may already have prepared this same leased surface while its
        // UI handoff is pending. Do not restore an older preset when that surface
        // is adopted after this acknowledged command.
        if (pendingResourceId_ == reply.lease.resourceId) {
            pendingModelInfo_.hasOriginalMaterial = currentModelInfo_.hasOriginalMaterial;
            pendingModelInfo_.materialPreset = currentModelInfo_.materialPreset;
        }
        NoteExternalFrameRequested(true);
        return true;
    }

    bool SetModelShading(qiewer::preview::ModelShadingMode mode, std::uint16_t angleDeg,
        std::uint64_t generation, std::wstring& error, const std::function<bool()>& cancelled) {
        if (!externalActive_.load(std::memory_order_acquire) ||
            currentGeneration_.load(std::memory_order_acquire) != generation ||
            !qiewer::preview::IsValidModelShadingMode(mode) ||
            !qiewer::preview::IsValidModelShadingAngle(angleDeg) ||
            (cancelled && cancelled())) return false;
        SurfaceReply reply;
        if (!client_.SetModelShading(
                generation, static_cast<std::uint8_t>(mode), angleDeg, reply, error, cancelled)) {
            return false;
        }
        std::unique_lock<std::mutex> lock(externalMutex_);
        if (!externalActive_.load(std::memory_order_acquire) ||
            currentGeneration_.load(std::memory_order_acquire) != generation || (cancelled && cancelled())) {
            lock.unlock();
            client_.ResetForNavigation();
            return false;
        }
        currentModelInfo_.shadingMode = static_cast<qiewer::preview::ModelShadingMode>(reply.shadingMode);
        currentModelInfo_.shadingAngleDeg = reply.shadingAngleDeg;
        currentModelInfo_.shadingAvailable = reply.shadingAvailable != 0u;
        if (pendingResourceId_ == reply.lease.resourceId) {
            pendingModelInfo_.shadingMode = currentModelInfo_.shadingMode;
            pendingModelInfo_.shadingAngleDeg = currentModelInfo_.shadingAngleDeg;
            pendingModelInfo_.shadingAvailable = currentModelInfo_.shadingAvailable;
        }
        NoteExternalFrameRequested(true);
        return true;
    }

    ModelWorkerPreviewBridge() = default;
    ~ModelWorkerPreviewBridge() {
        SetResizeWorkCallback({});
        SetRequestRenderCallback({});
        browse2dClient_.Shutdown();
        client_.Shutdown();
        BindResourceBudget(nullptr);
    }

    ModelWorkerPreviewBridge(const ModelWorkerPreviewBridge&) = delete;
    ModelWorkerPreviewBridge& operator=(const ModelWorkerPreviewBridge&) = delete;

    // The host wires this to its existing coalesced UI render request. The
    // callback must only enqueue/post that request; it must not touch D3D or
    // call Render synchronously from the worker callback.
    void SetRequestRenderCallback(std::function<void()> callback) {
        std::lock_guard<std::mutex> lock(renderRequestMutex_);
        requestRenderCallback_ = std::move(callback);
    }

    // AdvancedPreviewHost wires this to its existing coalesced worker queue.
    // The callback only enqueues a resize work item; it must not touch D3D or
    // call RunPendingResizeOnWorker synchronously from the UI thread.
    void SetResizeWorkCallback(std::function<void()> callback) {
        std::function<void()> schedule;
        {
            std::lock_guard<std::mutex> lock(resizeMutex_);
            resizeWorkCallback_ = std::move(callback);
            if (resizeWorkCallback_ && resizeRequest_ && !resizeDispatchPending_) {
                resizeDispatchPending_ = true;
                schedule = resizeWorkCallback_;
            }
        }
        if (schedule) schedule();
    }

    void SetInitialViewportSize(unsigned width, unsigned height) noexcept {
        width_.store(std::clamp(width, 1u, kMaxSurfaceEdge), std::memory_order_release);
        height_.store(std::clamp(height, 1u, kMaxSurfaceEdge), std::memory_order_release);
    }

    bool AttachSurface(qiewer::preview::NativeSurfaceHandle surface, std::wstring& error) {
        if (!legacy_.AttachSurface(surface, error)) return false;
        HWND hwnd = reinterpret_cast<HWND>(surface);
        hostWindow_ = hwnd;
        RECT rect{};
        if (hwnd && GetClientRect(hwnd, &rect)) {
            width_.store(static_cast<unsigned>(std::max<LONG>(1, rect.right - rect.left)), std::memory_order_release);
            height_.store(static_cast<unsigned>(std::max<LONG>(1, rect.bottom - rect.top)), std::memory_order_release);
        }
        return true;
    }

    bool ViewportSizeMatches(unsigned width, unsigned height) const noexcept {
        return width_.load(std::memory_order_acquire) == std::clamp(width, 1u, kMaxSurfaceEdge) &&
               height_.load(std::memory_order_acquire) == std::clamp(height, 1u, kMaxSurfaceEdge);
    }

    void Resize(unsigned width, unsigned height, std::uint64_t hostGeneration = 0u) {
        const unsigned boundedWidth = std::clamp(width, 1u, kMaxSurfaceEdge);
        const unsigned boundedHeight = std::clamp(height, 1u, kMaxSurfaceEdge);
        width_.store(boundedWidth, std::memory_order_release);
        height_.store(boundedHeight, std::memory_order_release);
        // Keep the host swap chain responsive for both the worker and legacy
        // paths. The external worker resize itself is queued below and never
        // waits on a pipe or GPU operation on this caller's thread.
        legacy_.Resize(boundedWidth, boundedHeight);
        if (!externalActive_.load(std::memory_order_acquire)) return;
        const std::uint64_t requestGeneration = hostGeneration != 0u
            ? hostGeneration
            : currentGeneration_.load(std::memory_order_acquire);
        QueueExternalResize(boundedWidth, boundedHeight, requestGeneration);
    }

private:
    void QueueExternalResize(unsigned width, unsigned height, std::uint64_t generation) {
        std::function<void()> schedule;
        {
            std::lock_guard<std::mutex> lock(resizeMutex_);
            ++resizeSerial_;
            if (resizeSerial_ == 0u) ++resizeSerial_;
            resizeRequest_ = ResizeRequest{
                width, height, generation, resizeSerial_};
            // A newer target supersedes an uncommitted reply. Closing this
            // duplicate handle leaves the current display lease untouched.
            resizeResult_.reset();
            if (resizeWorkCallback_ && !resizeDispatchPending_) {
                resizeDispatchPending_ = true;
                schedule = resizeWorkCallback_;
            }
        }
        if (schedule) schedule();
    }

public:
    // Called by the existing AdvancedPreviewHost worker after the resize work
    // callback has coalesced a request. It consumes only the latest target,
    // leaves a newer target queued, and never touches host D3D state. The UI
    // later adopts the reply from Render() after the callback requests a paint.
    bool RunPendingResizeOnWorker() {
        ResizeRequest request{};
        {
            std::lock_guard<std::mutex> lock(resizeMutex_);
            if (!resizeRequest_ || resizeInFlight_.load(std::memory_order_acquire)) {
                if (!resizeRequest_) resizeDispatchPending_ = false;
                return false;
            }
            request = *resizeRequest_;
            resizeRequest_.reset();
            resizeInFlight_.store(true, std::memory_order_release);
        }

        SurfaceReply reply;
        std::wstring error;
        const bool currentBeforeRequest =
            request.generation != 0u &&
            request.generation == currentGeneration_.load(std::memory_order_acquire) &&
            externalActive_.load(std::memory_order_acquire);
        bool resized = false;
        if (currentBeforeRequest) {
            try {
                const auto cancelResize = [this, expectedGen = request.generation, expectedSerial = request.serial]() {
                    return expectedGen != currentGeneration_.load(std::memory_order_acquire) ||
                           !externalActive_.load(std::memory_order_acquire);
                };
                resized = client_.ResizeModel(
                    request.generation, request.width, request.height, reply, error, cancelResize);
            } catch (...) {
                client_.ResetForNavigation();
                resized = false;
            }
        }

        std::function<void()> schedule;
        bool requestRender = false;
        {
            std::lock_guard<std::mutex> lock(resizeMutex_);
            resizeInFlight_.store(false, std::memory_order_release);
            const bool stillCurrent =
                request.generation == currentGeneration_.load(std::memory_order_acquire) &&
                externalActive_.load(std::memory_order_acquire);
            if (resized && stillCurrent && request.serial == resizeSerial_) {
                resizeResult_ = ResizeResult{std::move(reply), request.generation, request.serial};
                requestRender = true;
            }
            if (resizeRequest_ && resizeWorkCallback_) {
                // A WM_SIZE received while the previous target was rendering
                // must enqueue exactly one more host-worker item for the
                // latest target.
                resizeDispatchPending_ = true;
                schedule = resizeWorkCallback_;
            } else {
                resizeDispatchPending_ = false;
            }
        }
        if (schedule) schedule();
        if (requestRender) RequestRenderFromWorker();
        return resized;
    }

    void BindResourceBudget(fasticc::ResourceBudgetCoordinator* coordinator) {
        std::lock_guard<std::mutex> lock(budgetMutex_);
        if (budgetCoordinator_ == coordinator) return;
        if (budgetCoordinator_ && budgetOwnerId_ != 0u) {
            budgetCoordinator_->UnregisterOwner(budgetOwnerId_);
        }
        budgetCoordinator_ = coordinator;
        budgetOwnerId_ = 0u;
        if (budgetCoordinator_) {
            budgetOwnerId_ = budgetCoordinator_->RegisterOwner({
                "advanced-preview.3d-worker-shared-surface",
                0u,
                [this]() { return externalSurfaceBytes_.load(std::memory_order_acquire); },
                {}});
        }
    }

    void OnCurrentFileChanged(const std::wstring& path, std::uint64_t generation) {
        // Non-blocking warm navigation boundary: cancel any in-flight overlapped
        // IPC immediately without contending for ioMutex_ on the UI thread, and
        // when the worker is idle send ReleaseScene to reclaim scene buffers
        // while keeping the D3D11 device & compiled shaders warm across switches.
        ClearResizeRequests();
        ResetExternalState();
        currentGeneration_.store(generation, std::memory_order_release);
        if (warmSceneLoads_.load(std::memory_order_acquire) >= kWarmWorkerRotationScenes) {
            warmSceneLoads_.store(0u, std::memory_order_release);
            client_.CancelPendingIo();
            client_.ResetForNavigation();
        } else {
            client_.TryReleaseSceneWarmOrCancel(generation);
        }
        legacy_.OnCurrentFileChanged(path, generation);
    }

    qiewer::preview::PreviewProbeResult ProbeCurrentLightweight() const { return legacy_.ProbeCurrentLightweight(); }
    qiewer::preview::PreviewProbeResult ProbeLightweight(const std::wstring& path) const {
        return legacy_.ProbeLightweight(path);
    }

    bool DecodeBrowse2DFor(
        const std::wstring& path,
        qiewer::preview::Browse2DCpuPayload& outPayload,
        std::wstring& error,
        const qiewer::preview::pbr::CancelFn& cancelled = {}) const {
        outPayload = {};
        Browse2DReply reply;
        const std::uint64_t gen = browse2dGeneration_.fetch_add(1u, std::memory_order_relaxed) + 1u;
        const auto outcome = browse2dClient_.DecodeBrowse2D(path, gen, reply, error, cancelled);
        if (outcome == Browse2DTransportOutcome::Completed) {
            if (PopulateBrowse2DCpuPayload(std::move(reply), path, outPayload)) {
                return true;
            }
            error = L"3D worker: decoded empty 2D payload.";
            return false;
        }
        if (outcome == Browse2DTransportOutcome::Disabled ||
            outcome == Browse2DTransportOutcome::WorkerExecutableMissing) {
            return legacy_.DecodeBrowse2DFor(path, outPayload, error, cancelled);
        }
        return false;
    }

    bool DecodeBrowse2DBoundedFor(
        const std::wstring& path,
        std::uint32_t maximumEdge,
        qiewer::preview::Browse2DCpuPayload& outPayload,
        std::uint32_t& sourceWidth,
        std::uint32_t& sourceHeight,
        std::wstring& error,
        const qiewer::preview::pbr::CancelFn& cancelled = {}) const {
        outPayload = {};
        sourceWidth = 0u;
        sourceHeight = 0u;
        Browse2DReply reply;
        const std::uint64_t gen = browse2dGeneration_.fetch_add(1u, std::memory_order_relaxed) + 1u;
        const auto outcome = browse2dClient_.DecodeBrowse2DBounded(
            path, gen, maximumEdge, reply, error, cancelled);
        if (outcome == Browse2DTransportOutcome::Completed) {
            sourceWidth = reply.sourceWidth;
            sourceHeight = reply.sourceHeight;
            if (PopulateBrowse2DCpuPayload(std::move(reply), path, outPayload)) {
                return true;
            }
            error = L"3D worker: decoded empty bounded 2D payload.";
            return false;
        }
        if (outcome == Browse2DTransportOutcome::Disabled ||
            outcome == Browse2DTransportOutcome::WorkerExecutableMissing) {
            // Keep explicit fallback reference when out-of-proc 2D worker is disabled.
            return legacy_.DecodeBrowse2DBoundedFor(
                path, maximumEdge, outPayload, sourceWidth, sourceHeight, error, cancelled);
        }
        return false;
    }

    bool PrepareFromCpuFor(
        const qiewer::preview::Browse2DCpuPayload& payload,
        std::uint64_t generation,
        const std::wstring& sourcePath,
        qiewer::preview::PreparedPreview& out,
        std::wstring& error) const {
        return legacy_.PrepareFromCpuFor(payload, generation, sourcePath, out, error);
    }

    bool PrepareBrowse2DFor(
        const std::wstring& path,
        std::uint64_t generation,
        qiewer::preview::PreparedPreview& out,
        std::wstring& error,
        const qiewer::preview::pbr::CancelFn& cancelled = {}) const {
        qiewer::preview::Browse2DCpuPayload payload;
        if (!DecodeBrowse2DFor(path, payload, error, cancelled)) return false;
        return PrepareFromCpuFor(payload, generation, path, out, error);
    }

    bool PrepareAdvancedFor(
        const std::wstring& path,
        std::uint64_t generation,
        qiewer::preview::AdvancedPreviewMode mode,
        qiewer::preview::PreparedPreview& out,
        std::wstring& error,
        const qiewer::preview::pbr::CancelFn& cancelled = {},
        bool forceSelectedAsBaseColor = false,
        qiewer::preview::PreviewShape pbrShape = qiewer::preview::PreviewShape::Sphere,
        bool deferModelGpuUpload = false) const {
        if (mode != qiewer::preview::AdvancedPreviewMode::Model3D) {
            return legacy_.PrepareAdvancedFor(
                path, generation, mode, out, error, cancelled,
                forceSelectedAsBaseColor, pbrShape, deferModelGpuUpload);
        }
        if (cancelled && cancelled()) {
            error = L"模型加载已取消。";
            return false;
        }
        const unsigned width = width_.load(std::memory_order_acquire);
        const unsigned height = height_.load(std::memory_order_acquire);
        if (deferModelGpuUpload) {
            if (!client_.LoadModel(path, generation, width, height, true, nullptr, error, cancelled)) return false;
            warmSceneLoads_.fetch_add(1u, std::memory_order_relaxed);
            if (cancelled && cancelled()) {
                client_.TryReleaseSceneWarmOrCancel(generation);
                error = L"模型加载已取消。";
                return false;
            }
            out = {};
            out.kind = qiewer::preview::PreparedPreviewKind::AdvancedModel;
            out.generation = generation;
            out.sourcePath = path;
            out.resolvedPath = path;
            out.formatLabel = kStagedMarker;
            out.targetMode = qiewer::preview::AdvancedPreviewMode::Model3D;
            // AdvancedPreviewHost already uses deferredModel only as its staged
            // handoff discriminator.  This empty sentinel carries no model data;
            // the real CPU/GPU scene remains wholly inside the worker.
            out.deferredModel = std::make_shared<qiewer::preview::ModelData>();
            return true;
        }

        SurfaceReply reply;
        if (!client_.LoadModel(path, generation, width, height, false, &reply, error, cancelled)) return false;
        warmSceneLoads_.fetch_add(1u, std::memory_order_relaxed);
        if (cancelled && cancelled()) {
            client_.TryReleaseSceneWarmOrCancel(generation);
            error = L"模型加载已取消。";
            return false;
        }
        return ImportSurface(reply, path, generation, out, error);
    }

    bool RealizePreparedForCommit(
        qiewer::preview::PreparedPreview& prepared,
        std::wstring& error,
        const qiewer::preview::pbr::CancelFn& cancelled = {}) const {
        if (prepared.kind != qiewer::preview::PreparedPreviewKind::AdvancedModel ||
            prepared.formatLabel != kStagedMarker) {
            return legacy_.RealizePreparedForCommit(prepared, error, cancelled);
        }
        if (cancelled && cancelled()) {
            error = L"模型加载已取消。";
            return false;
        }
        SurfaceReply reply;
        if (!client_.ActivateStagedModel(prepared.generation, reply, error, cancelled)) return false;
        const std::wstring sourcePath = prepared.sourcePath;
        const std::uint64_t generation = prepared.generation;
        const unsigned width = width_.load(std::memory_order_acquire);
        const unsigned height = height_.load(std::memory_order_acquire);
        // Bring the staged frame to the actual viewport before accepting
        // input. Otherwise the first gesture can race the resize pipe call.
        if ((reply.surface.width != width || reply.surface.height != height) &&
            !client_.ResizeModel(generation, width, height, reply, error, cancelled)) return false;
        qiewer::preview::PreparedPreview imported;
        if (!ImportSurface(reply, sourcePath, generation, imported, error)) return false;
        prepared = std::move(imported);
        return true;
    }

    bool PrepareEnvironmentFor(
        const std::wstring& path,
        std::uint64_t generation,
        qiewer::preview::PreparedPreview& out,
        std::wstring& error,
        const qiewer::preview::pbr::CancelFn& cancelled = {}) const {
        if (!externalActive_.load(std::memory_order_acquire)) {
            return legacy_.PrepareEnvironmentFor(path, generation, out, error, cancelled);
        }
        if (cancelled && cancelled()) return false;
        if (!client_.SetEnvironment(path, generation, false, error, cancelled)) return false;
        out = {};
        out.kind = qiewer::preview::PreparedPreviewKind::Environment;
        out.generation = generation;
        out.sourcePath = path;
        out.resolvedPath = path;
        out.formatLabel = kEnvironmentMarker;
        return true;
    }

    bool PrepareEnvironmentFileFor(
        const std::wstring& sourcePath,
        const std::wstring& environmentPath,
        std::uint64_t generation,
        qiewer::preview::PreparedPreview& out,
        std::wstring& error,
        const qiewer::preview::pbr::CancelFn& cancelled = {}) const {
        if (!externalActive_.load(std::memory_order_acquire)) {
            return legacy_.PrepareEnvironmentFileFor(
                sourcePath, environmentPath, generation, out, error, cancelled);
        }
        if (cancelled && cancelled()) return false;
        if (!client_.SetEnvironment(environmentPath, generation, true, error, cancelled)) return false;
        out = {};
        out.kind = qiewer::preview::PreparedPreviewKind::Environment;
        out.generation = generation;
        out.sourcePath = sourcePath;
        out.resolvedPath = environmentPath;
        out.formatLabel = kEnvironmentMarker;
        return true;
    }

    bool PrepareProceduralEnvironmentFor(
        const std::wstring& sourcePath,
        qiewer::preview::ModelEnvironmentPreset preset,
        std::uint64_t generation,
        qiewer::preview::PreparedPreview& out,
        std::wstring& error,
        const qiewer::preview::pbr::CancelFn& cancelled = {}) const {
        if (preset == qiewer::preview::ModelEnvironmentPreset::Default) {
            if (!externalActive_.load(std::memory_order_acquire)) {
                out = {};
                out.kind = qiewer::preview::PreparedPreviewKind::Environment;
                out.generation = generation;
                out.sourcePath = sourcePath;
                return true;
            }
            if (cancelled && cancelled()) return false;
            if (!client_.SetEnvironmentPreset(generation, 2u, error, cancelled)) return false;
            out = {};
            out.kind = qiewer::preview::PreparedPreviewKind::Environment;
            out.generation = generation;
            out.sourcePath = sourcePath;
            return true;
        }
        if (preset != qiewer::preview::ModelEnvironmentPreset::BlueSky &&
            preset != qiewer::preview::ModelEnvironmentPreset::Sunset) {
            error = L"Unsupported procedural sky environment preset.";
            return false;
        }
        if (!externalActive_.load(std::memory_order_acquire)) {
            return legacy_.PrepareProceduralEnvironmentFor(sourcePath, preset, generation, out, error);
        }
        if (cancelled && cancelled()) return false;
        const std::uint8_t mode = preset == qiewer::preview::ModelEnvironmentPreset::BlueSky ? 3u : 4u;
        if (!client_.SetEnvironmentPreset(generation, mode, error, cancelled)) return false;
        out = {};
        out.kind = qiewer::preview::PreparedPreviewKind::Environment;
        out.generation = generation;
        out.sourcePath = sourcePath;
        out.formatLabel = kEnvironmentMarker;
        return true;
    }

    void ClearEnvironment() noexcept {
        if (!externalActive_.load(std::memory_order_acquire)) {
            legacy_.ClearEnvironment();
        }
        hasWorkerEnvironment_.store(false, std::memory_order_release);
        modelEnvironmentPreset_.store(
            static_cast<std::uint8_t>(qiewer::preview::ModelEnvironmentPreset::Default),
            std::memory_order_release);
    }

    void SetModelEnvironmentPresetState(qiewer::preview::ModelEnvironmentPreset preset) noexcept {
        hasWorkerEnvironment_.store(
            preset != qiewer::preview::ModelEnvironmentPreset::Default,
            std::memory_order_release);
        modelEnvironmentPreset_.store(static_cast<std::uint8_t>(preset), std::memory_order_release);
    }

    qiewer::preview::ModelEnvironmentPreset CurrentModelEnvironmentPreset() const noexcept {
        return static_cast<qiewer::preview::ModelEnvironmentPreset>(
            modelEnvironmentPreset_.load(std::memory_order_acquire));
    }

    bool WireframeEnabled() const noexcept {
        return externalActive_.load(std::memory_order_acquire)
            ? modelWireframeEnabled_.load(std::memory_order_acquire)
            : legacy_.WireframeEnabled();
    }

    bool XRayEnabled() const noexcept {
        return externalActive_.load(std::memory_order_acquire)
            ? modelXRayEnabled_.load(std::memory_order_acquire)
            : legacy_.XRayEnabled();
    }

    void CancelActiveModelIo() const noexcept {
        client_.CancelPendingIo();
    }

    bool ApplyProbe(
        qiewer::preview::PreviewProbeResult probe,
        std::uint64_t currentGeneration,
        const std::wstring& currentPath) {
        return legacy_.ApplyProbe(std::move(probe), currentGeneration, currentPath);
    }

    bool PrepareBrowse2D(qiewer::preview::PreparedPreview& out, std::wstring& error) const {
        return legacy_.PrepareBrowse2D(out, error);
    }
    bool PrepareAdvanced(
        qiewer::preview::AdvancedPreviewMode mode,
        qiewer::preview::PreparedPreview& out,
        std::wstring& error) const {
        return legacy_.PrepareAdvanced(mode, out, error);
    }
    bool PrepareEnvironment(qiewer::preview::PreparedPreview& out, std::wstring& error) const {
        return legacy_.PrepareEnvironment(out, error);
    }

    bool Commit(
        qiewer::preview::PreparedPreview&& prepared,
        std::uint64_t currentGeneration,
        const std::wstring& currentPath) {
        if (prepared.externalModelFrame) {
            const unsigned surfaceWidth = prepared.image.width > 0
                ? static_cast<unsigned>(prepared.image.width) : 0u;
            const unsigned surfaceHeight = prepared.image.height > 0
                ? static_cast<unsigned>(prepared.image.height) : 0u;
            const bool committed = legacy_.CommitExternalModelFrame(
                std::move(prepared), currentGeneration, currentPath);
            if (!committed) return false;
            {
                std::lock_guard<std::mutex> lock(externalMutex_);
                currentKeyedMutex_ = std::move(pendingKeyedMutex_);
                currentResourceId_ = pendingResourceId_;
                currentModelInfo_ = pendingModelInfo_;
                pendingModelInfo_ = {};
                pendingResourceId_ = 0u;
                externalSurfaceBytes_.store(pendingSurfaceBytes_, std::memory_order_release);
                pendingSurfaceBytes_ = 0u;
            }
            currentSurfaceWidth_.store(surfaceWidth, std::memory_order_release);
            currentSurfaceHeight_.store(surfaceHeight, std::memory_order_release);
            currentSurfaceGeneration_.store(currentGeneration, std::memory_order_release);
            externalActive_.store(true, std::memory_order_release);
            // CPU staging can precede the window's final size. Converge on the
            // current viewport through the same queue used by interactive resize.
            const unsigned width = width_.load(std::memory_order_acquire);
            const unsigned height = height_.load(std::memory_order_acquire);
            if (surfaceWidth != width || surfaceHeight != height) {
                QueueExternalResize(width, height, currentGeneration);
            }
            return true;
        }
        if (prepared.kind == qiewer::preview::PreparedPreviewKind::Environment &&
            prepared.formatLabel == kEnvironmentMarker &&
            externalActive_.load(std::memory_order_acquire)) {
            return prepared.generation == currentGeneration && SamePath(prepared.sourcePath, currentPath);
        }
        return legacy_.Commit(std::move(prepared), currentGeneration, currentPath);
    }

    qiewer::preview::PreviewButtonState ButtonState() const { return legacy_.ButtonState(); }
    qiewer::preview::PreviewToolbarProfile ToolbarProfile() const { return legacy_.ToolbarProfile(); }
    const std::vector<qiewer::preview::PreviewToolbarAction>& ToolbarActions() const { return legacy_.ToolbarActions(); }

    qiewer::preview::PreviewCommandEffect Execute(qiewer::preview::PreviewCommand command) {
        if (!externalActive_.load(std::memory_order_acquire)) return legacy_.Execute(command);
        qiewer::preview::PreviewCommandEffect effect{};
        switch (command) {
        case qiewer::preview::PreviewCommand::Exit:
        case qiewer::preview::PreviewCommand::Open:
            return legacy_.Execute(command);
        case qiewer::preview::PreviewCommand::Fit:
            if (client_.TryControl(ControlCommand::Fit, CurrentGeneration())) NoteExternalFrameRequested(false);
            effect.redraw = true;
            return effect;
        case qiewer::preview::PreviewCommand::Reset:
            effect.redraw = client_.TryControl(ControlCommand::Reset, CurrentGeneration());
            if (effect.redraw) {
                NoteExternalFrameRequested(false);
                std::lock_guard<std::mutex> lock(externalMutex_);
                currentModelInfo_.focalLengthMm = qiewer::preview::D3D11PreviewRenderer::kDefaultModelFocalLengthMm;
            }
            return effect;
        case qiewer::preview::PreviewCommand::ToggleEnvironment:
            effect.redraw = client_.TryControl(ControlCommand::ToggleEnvironment, CurrentGeneration());
            if (effect.redraw) NoteExternalFrameRequested(false);
            return effect;
        case qiewer::preview::PreviewCommand::ToggleWireframe:
            if (client_.TryControl(ControlCommand::ToggleWireframe, CurrentGeneration())) {
                modelWireframeEnabled_.store(!modelWireframeEnabled_.load(std::memory_order_acquire),
                    std::memory_order_release);
                NoteExternalFrameRequested(false);
            }
            effect.redraw = true;
            return effect;
        case qiewer::preview::PreviewCommand::ToggleXRay:
            if (client_.TryControl(ControlCommand::ToggleXRay, CurrentGeneration())) {
                modelXRayEnabled_.store(!modelXRayEnabled_.load(std::memory_order_acquire),
                    std::memory_order_release);
                NoteExternalFrameRequested(false);
            }
            effect.redraw = true;
            return effect;
        default:
            return legacy_.Execute(command);
        }
    }

    void ApplyPbrPreviewState(const qiewer::preview::pbr::PreviewState& state) { legacy_.ApplyPbrPreviewState(state); }
    const qiewer::preview::pbr::PreviewState& PbrPreviewState() const noexcept { return legacy_.PbrPreviewState(); }
    void SetPbrGeneratorParams(const qiewer::preview::pbr::Params& params) { legacy_.SetPbrGeneratorParams(params); }
    qiewer::preview::pbr::Params PbrGeneratorParams() const { return legacy_.PbrGeneratorParams(); }
    const std::shared_ptr<qiewer::preview::pbr::Result>& ResolvedPbrMapSet() const noexcept {
        return legacy_.ResolvedPbrMapSet();
    }
    const std::wstring& PbrProjectName() const noexcept { return legacy_.PbrProjectName(); }
    qiewer::preview::PreviewShape Shape() const noexcept { return legacy_.Shape(); }
    bool Hdr360ViewEnabled() const noexcept { return legacy_.Hdr360ViewEnabled(); }

    void LeaveAdvanced() {
        if (externalActive_.load(std::memory_order_acquire)) {
            ClearResizeRequests();
            ResetExternalState();
            client_.TryReleaseSceneWarmOrCancel(CurrentGeneration());
        }
        legacy_.LeaveAdvanced();
    }

    bool RestoreHdrBrowse2D() { return legacy_.RestoreHdrBrowse2D(); }

    void ClearForNavigation() {
        ClearResizeRequests();
        ResetExternalState();
        client_.TryReleaseSceneWarmOrCancel(CurrentGeneration());
        legacy_.ClearForNavigation();
    }

    bool SurfaceShouldBeVisible() const { return legacy_.SurfaceShouldBeVisible(); }
    bool HasEnvironment() const {
        return externalActive_.load(std::memory_order_acquire)
            ? hasWorkerEnvironment_.load(std::memory_order_acquire)
            : legacy_.HasEnvironment();
    }
    bool Browse2DActive() const { return legacy_.Browse2DActive(); }
    bool Browse2DImageBounds(RECT& bounds) const { return legacy_.Browse2DImageBounds(bounds); }
    bool SetBrowse2DPresentationRect(const RECT& rect) { return legacy_.SetBrowse2DPresentationRect(rect); }
    bool InteractiveContentActive() const { return legacy_.InteractiveContentActive(); }
    bool AdvancedActive() const { return legacy_.AdvancedActive(); }
    qiewer::preview::AdvancedPreviewMode ActiveMode() const { return legacy_.ActiveMode(); }

    void Orbit(float dx, float dy) {
        if (externalActive_.load(std::memory_order_acquire)) {
            if (client_.TryControl(ControlCommand::Orbit, CurrentGeneration(), dx, dy)) NoteExternalFrameRequested(false);
        } else legacy_.Orbit(dx, dy);
    }
    void Roll(float dx) {
        if (externalActive_.load(std::memory_order_acquire)) {
            if (client_.TryControl(ControlCommand::Roll, CurrentGeneration(), dx, 0.0f)) NoteExternalFrameRequested(false);
        } else legacy_.Roll(dx);
    }
    void ResetRoll() {
        if (externalActive_.load(std::memory_order_acquire)) {
            if (client_.TryControl(ControlCommand::ResetRoll, CurrentGeneration())) NoteExternalFrameRequested(false);
        } else legacy_.ResetRoll();
    }
    bool SubmitModelOrbit(float dx, float dy) {
        if (!externalActive_.load(std::memory_order_acquire)) {
            legacy_.Orbit(dx, dy);
            legacy_.Render();
            return true;
        }
        if (orbitFrameRequestedAt_ != 0u) return false;
        bool busy = false;
        if (!client_.TryControl(ControlCommand::Orbit, CurrentGeneration(), dx, dy, &busy)) {
            return !busy; // Busy keeps the motion pending; a dead transport retires it.
        }
        NoteExternalFrameRequested(true);
        return true;
    }
    bool SubmitModelRoll(float dx) {
        if (!externalActive_.load(std::memory_order_acquire)) {
            legacy_.Roll(dx);
            legacy_.Render();
            return true;
        }
        if (orbitFrameRequestedAt_ != 0u) return false;
        bool busy = false;
        if (!client_.TryControl(ControlCommand::Roll, CurrentGeneration(), dx, 0.0f, &busy)) {
            return !busy;
        }
        NoteExternalFrameRequested(true);
        return true;
    }
    bool ModelOrbitFramePending() const noexcept {
        return orbitFrameRequestedAt_ != 0u && externalActive_.load(std::memory_order_acquire);
    }
    void PollModelOrbitFrame() {
        if (!ModelOrbitFramePending()) return;
        RenderExternalFrame(0u);
        // Stop ticking for an unresponsive worker. Navigation and resize
        // retain their existing transport recovery paths.
        if (orbitFrameRequestedAt_ != 0u && GetTickCount64() - orbitFrameRequestedAt_ >= 1000u) {
            orbitFrameRequestedAt_.store(0u, std::memory_order_release);
            pendingExternalFrames_.store(0u, std::memory_order_release);
        }
    }
    void OrbitLight(float dx, float dy) {
        if (externalActive_.load(std::memory_order_acquire)) {
            if (client_.TryControl(ControlCommand::OrbitLight, CurrentGeneration(), dx, dy)) NoteExternalFrameRequested(false);
        } else legacy_.OrbitLight(dx, dy);
    }
    void Pan(float dx, float dy) {
        if (externalActive_.load(std::memory_order_acquire)) {
            if (client_.TryControl(ControlCommand::Pan, CurrentGeneration(), dx, dy)) NoteExternalFrameRequested(false);
        } else legacy_.Pan(dx, dy);
    }
    void Zoom(float delta) {
        if (externalActive_.load(std::memory_order_acquire)) {
            if (client_.TryControl(ControlCommand::Zoom, CurrentGeneration(), delta, 0.0f)) NoteExternalFrameRequested(false);
        } else legacy_.Zoom(delta);
    }
    void AdjustFocalLength(float delta) {
        if (externalActive_.load(std::memory_order_acquire)) {
            if (client_.TryControl(ControlCommand::AdjustFocalLength, CurrentGeneration(), delta)) {
                NoteExternalFrameRequested(false);
                std::lock_guard<std::mutex> lock(externalMutex_);
                auto& focalLength = currentModelInfo_.focalLengthMm;
                focalLength = qiewer::preview::D3D11PreviewRenderer::AdjustedModelFocalLength(focalLength, delta);
            }
        } else {
            legacy_.AdjustFocalLength(delta);
        }
    }
    void FitBrowse2D() { legacy_.FitBrowse2D(); }
    void ActualBrowse2D() { legacy_.ActualBrowse2D(); }
    bool ToggleBrowse2DFitAndActual(int x, int y) { return legacy_.ToggleBrowse2DFitAndActual(x, y); }
    bool PromoteBrowse2DToHdr360() { return legacy_.PromoteBrowse2DToHdr360(); }
    bool FocusAtScreen(int x, int y) {
        if (!externalActive_.load(std::memory_order_acquire)) {
            return legacy_.FocusAtScreen(x, y);
        }
        // While a resize is in flight the worker may already be rendering the
        // new dimensions, while the host still displays the old lease. Reject
        // the pick until the matching lease is adopted instead of mapping it
        // against the wrong depth buffer.
        if (ResizePending()) return false;
        const unsigned displayWidth = DisplayWidth();
        const unsigned displayHeight = DisplayHeight();
        const unsigned remoteWidth = currentSurfaceWidth_.load(std::memory_order_acquire);
        const unsigned remoteHeight = currentSurfaceHeight_.load(std::memory_order_acquire);
        const std::uint64_t generation = currentGeneration_.load(std::memory_order_acquire);
        if (displayWidth == 0u || displayHeight == 0u || remoteWidth == 0u || remoteHeight == 0u ||
            currentSurfaceGeneration_.load(std::memory_order_acquire) != generation ||
            x < 0 || y < 0 || static_cast<unsigned>(x) >= displayWidth ||
            static_cast<unsigned>(y) >= displayHeight) {
            return false;
        }
        const auto mapCoordinate = [](int coordinate, unsigned display, unsigned remote) {
            const std::uint64_t numerator =
                (static_cast<std::uint64_t>(static_cast<unsigned>(coordinate)) * 2u + 1u) * remote;
            const unsigned mapped = static_cast<unsigned>(numerator / (2u * display));
            return std::min(remote - 1u, mapped);
        };
        const unsigned remoteX = mapCoordinate(x, displayWidth, remoteWidth);
        const unsigned remoteY = mapCoordinate(y, displayHeight, remoteHeight);
        const bool ok = client_.TryControl(
            ControlCommand::Focus, generation,
            static_cast<float>(remoteX), static_cast<float>(remoteY));
        if (ok) NoteExternalFrameRequested(false);
        return ok;
    }

    void Render(bool waitForWorker = true) {
        if (!externalActive_.load(std::memory_order_acquire)) {
            legacy_.Render();
            return;
        }
        RenderExternalFrame(!waitForWorker || ModelOrbitFramePending() ? 0u : 16u);
    }

    const std::wstring& CurrentPath() const { return legacy_.CurrentPath(); }
    std::uint64_t CurrentGeneration() const { return legacy_.CurrentGeneration(); }
    const qiewer::preview::PreviewProbeResult& CurrentProbe() const { return legacy_.CurrentProbe(); }

private:
    void NoteExternalFrameRequested(bool armTickerNow) const noexcept {
        pendingExternalFrames_.fetch_add(1u, std::memory_order_acq_rel);
        if (armTickerNow) orbitFrameRequestedAt_.store(GetTickCount64(), std::memory_order_release);
    }

    void RenderExternalFrame(DWORD waitMs) {
        AdoptReadyResize();
        Microsoft::WRL::ComPtr<IDXGIKeyedMutex> keyed;
        {
            std::lock_guard<std::mutex> lock(externalMutex_);
            keyed = currentKeyedMutex_;
        }
        if (!keyed) return;
        // The ViewerApp ticker retries an unfinished worker frame. Synchronous
        // commands retain the bounded wait and arm the ticker only if the worker
        // has not released the shared texture yet.
        const HRESULT acquired = keyed->AcquireSync(1u, waitMs);
        if (acquired != S_OK) {
            if (pendingExternalFrames_.load(std::memory_order_acquire) != 0u &&
                orbitFrameRequestedAt_.load(std::memory_order_acquire) == 0u) {
                orbitFrameRequestedAt_.store(GetTickCount64(), std::memory_order_release);
            }
            return;
        }
        legacy_.DrawExternalFrame();
        const HRESULT released = keyed->ReleaseSync(0u);
        std::uint32_t remaining = pendingExternalFrames_.load(std::memory_order_acquire);
        while (remaining != 0u &&
               !pendingExternalFrames_.compare_exchange_weak(
                   remaining, remaining - 1u, std::memory_order_acq_rel, std::memory_order_acquire)) {
        }
        if (remaining <= 1u) {
            orbitFrameRequestedAt_.store(0u, std::memory_order_release);
        } else {
            orbitFrameRequestedAt_.store(GetTickCount64(), std::memory_order_release);
        }
        if (SUCCEEDED(released)) legacy_.PresentExternalFrame();
    }

    bool ImportSurface(
        const SurfaceReply& reply,
        const std::wstring& path,
        std::uint64_t generation,
        qiewer::preview::PreparedPreview& out,
        std::wstring& error) const {
        if (ValidateSurfaceDescriptor(reply.surface) != ErrorCode::None ||
            ValidateLease(reply.lease) != ErrorCode::None || !reply.transferredHandle) {
            error = L"3D worker returned an invalid shared-surface lease.";
            return false;
        }
        Microsoft::WRL::ComPtr<IDXGIKeyedMutex> keyed;
        if (!legacy_.PrepareExternalModelFrame(
                reply.transferredHandle.Get(), reply.surface.width, reply.surface.height,
                path, generation, out, keyed, error)) {
            return false;
        }
        std::lock_guard<std::mutex> lock(externalMutex_);
        pendingKeyedMutex_ = std::move(keyed);
        pendingResourceId_ = reply.lease.resourceId;
        pendingSurfaceBytes_ = static_cast<std::size_t>(reply.surface.byteSize);
        ModelInfo info{};
        info.sourceFaces = {reply.triangleCount, reply.quadCount, reply.ngonCount};
        info.sourceBytes = reply.sourceBytes;
        info.focalLengthMm = currentModelInfo_.focalLengthMm > 0.0f
            ? currentModelInfo_.focalLengthMm
            : qiewer::preview::D3D11PreviewRenderer::kDefaultModelFocalLengthMm;
        info.shadingMode = static_cast<qiewer::preview::ModelShadingMode>(reply.shadingMode);
        info.shadingAngleDeg = reply.shadingAngleDeg;
        info.shadingAvailable = reply.shadingAvailable != 0u;
        info.hasOriginalMaterial = reply.hasOriginalMaterial != 0u;
        info.materialPreset = static_cast<qiewer::preview::ModelMaterialPreset>(reply.materialPreset);
        pendingModelInfo_ = info;
        return true;
    }

    void ResetExternalState() const {
        ClearResizeRequests();
        orbitFrameRequestedAt_.store(0u, std::memory_order_release);
        pendingExternalFrames_.store(0u, std::memory_order_release);
        externalActive_.store(false, std::memory_order_release);
        hasWorkerEnvironment_.store(false, std::memory_order_release);
        modelEnvironmentPreset_.store(
            static_cast<std::uint8_t>(qiewer::preview::ModelEnvironmentPreset::Default),
            std::memory_order_release);
        modelWireframeEnabled_.store(false, std::memory_order_release);
        modelXRayEnabled_.store(false, std::memory_order_release);
        externalSurfaceBytes_.store(0u, std::memory_order_release);
        currentSurfaceWidth_.store(0u, std::memory_order_release);
        currentSurfaceHeight_.store(0u, std::memory_order_release);
        currentSurfaceGeneration_.store(0u, std::memory_order_release);
        std::lock_guard<std::mutex> lock(externalMutex_);
        currentKeyedMutex_.Reset();
        pendingKeyedMutex_.Reset();
        currentResourceId_ = 0u;
        pendingResourceId_ = 0u;
        pendingSurfaceBytes_ = 0u;
        currentModelInfo_ = {};
        pendingModelInfo_ = {};
    }

    void ClearResizeRequests() const {
        std::lock_guard<std::mutex> lock(resizeMutex_);
        ++resizeSerial_;
        if (resizeSerial_ == 0u) ++resizeSerial_;
        resizeRequest_.reset();
        resizeResult_.reset();
        resizeDispatchPending_ = false;
    }

    void RequestRenderFromWorker() const {
        try {
            std::function<void()> callback;
            {
                std::lock_guard<std::mutex> lock(renderRequestMutex_);
                callback = requestRenderCallback_;
            }
            if (callback) callback();
        } catch (...) {
            // A failed UI post must leave the current lease untouched. The
            // host's next ordinary paint/resize can still adopt the reply.
        }
    }

    bool ResizePending() const {
        if (resizeInFlight_.load(std::memory_order_acquire)) return true;
        std::lock_guard<std::mutex> lock(resizeMutex_);
        return resizeRequest_.has_value() || resizeResult_.has_value();
    }

    unsigned DisplayWidth() const noexcept {
        RECT rect{};
        if (hostWindow_ && GetClientRect(hostWindow_, &rect)) {
            const LONG width = rect.right - rect.left;
            return width > 0 ? static_cast<unsigned>(width) : 0u;
        }
        return width_.load(std::memory_order_acquire);
    }

    unsigned DisplayHeight() const noexcept {
        RECT rect{};
        if (hostWindow_ && GetClientRect(hostWindow_, &rect)) {
            const LONG height = rect.bottom - rect.top;
            return height > 0 ? static_cast<unsigned>(height) : 0u;
        }
        return height_.load(std::memory_order_acquire);
    }

    void AdoptReadyResize() {
        std::optional<ResizeResult> result;
        std::uint64_t currentSerial = 0u;
        {
            std::lock_guard<std::mutex> lock(resizeMutex_);
            if (!resizeResult_) return;
            result = std::move(resizeResult_);
            resizeResult_.reset();
            currentSerial = resizeSerial_;
        }
        if (!result || !externalActive_.load(std::memory_order_acquire) ||
            result->serial != currentSerial ||
            result->generation != currentGeneration_.load(std::memory_order_acquire) ||
            ValidateSurfaceDescriptor(result->reply.surface) != ErrorCode::None ||
            ValidateLease(result->reply.lease) != ErrorCode::None ||
            !result->reply.transferredHandle) {
            return;
        }

        const std::wstring path = legacy_.CurrentPath();
        const std::uint64_t generation = result->generation;
        if (path.empty()) return;
        Microsoft::WRL::ComPtr<IDXGIKeyedMutex> keyed;
        qiewer::preview::PreparedPreview prepared;
        std::wstring error;
        if (!legacy_.PrepareExternalModelFrame(
                result->reply.transferredHandle.Get(), result->reply.surface.width,
                result->reply.surface.height, path, generation, prepared, keyed, error) ||
            !legacy_.CommitExternalModelFrame(std::move(prepared), generation, path)) {
            return;
        }

        {
            std::lock_guard<std::mutex> lock(externalMutex_);
            currentKeyedMutex_ = std::move(keyed);
            currentResourceId_ = result->reply.lease.resourceId;
            externalSurfaceBytes_.store(
                static_cast<std::size_t>(result->reply.surface.byteSize),
                std::memory_order_release);
        }
        currentSurfaceWidth_.store(result->reply.surface.width, std::memory_order_release);
        currentSurfaceHeight_.store(result->reply.surface.height, std::memory_order_release);
        currentSurfaceGeneration_.store(generation, std::memory_order_release);
    }

    static bool SamePath(const std::wstring& left, const std::wstring& right) noexcept {
        return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
    }

    static constexpr wchar_t kStagedMarker[] = L"3D Worker Staged";
    static constexpr wchar_t kEnvironmentMarker[] = L"3D Worker Environment";
    static constexpr std::uint32_t kWarmWorkerRotationScenes = 200u;

    static bool PopulateBrowse2DCpuPayload(
        Browse2DReply&& reply,
        const std::wstring& sourcePath,
        qiewer::preview::Browse2DCpuPayload& outPayload) {
        outPayload = {};
        outPayload.formatLabel = std::move(reply.formatLabel);
        if (reply.kind == Browse2DPayloadKind::HdrHalfRgba) {
            if (reply.width == 0u || reply.height == 0u || reply.hdrRgba16.empty()) return false;
            auto hdr = std::make_shared<qiewer::preview::HdrImageData>();
            hdr->width = static_cast<int>(reply.width);
            hdr->height = static_cast<int>(reply.height);
            hdr->rgba16 = std::move(reply.hdrRgba16);
            hdr->sourcePath = sourcePath;
            hdr->explicitEquirectangular = reply.explicitEquirectangular;
            hdr->suggestedEquirectangular = reply.suggestedEquirectangular;
            outPayload.kind = qiewer::preview::Browse2DCpuPayload::Kind::Hdr;
            outPayload.hdr = std::move(hdr);
            return !outPayload.empty();
        }
        if (reply.kind == Browse2DPayloadKind::TextureRgba8 ||
            reply.kind == Browse2DPayloadKind::TextureDdsEncoded) {
            if (reply.width == 0u || reply.height == 0u || reply.textureBytes.empty()) return false;
            auto tex = std::make_shared<qiewer::preview::TextureImageData>();
            tex->width = static_cast<int>(reply.width);
            tex->height = static_cast<int>(reply.height);
            tex->sourceLabel = outPayload.formatLabel;
            if (reply.kind == Browse2DPayloadKind::TextureDdsEncoded) {
                tex->storage = qiewer::preview::TextureStorage::Dds;
                tex->encoded = std::move(reply.textureBytes);
            } else {
                tex->storage = qiewer::preview::TextureStorage::Rgba8;
                tex->rgba8 = std::move(reply.textureBytes);
            }
            outPayload.kind = qiewer::preview::Browse2DCpuPayload::Kind::Texture;
            outPayload.texture = std::move(tex);
            return !outPayload.empty();
        }
        return false;
    }

    mutable qiewer::integration::QiewerPreviewBridge legacy_{};
    mutable ModelWorkerClient client_{};
    mutable ModelWorkerClient browse2dClient_{true};
    mutable std::atomic<std::uint64_t> browse2dGeneration_{0u};
    mutable std::atomic<std::uint32_t> warmSceneLoads_{0u};
    mutable std::mutex externalMutex_;
    mutable Microsoft::WRL::ComPtr<IDXGIKeyedMutex> pendingKeyedMutex_;
    mutable Microsoft::WRL::ComPtr<IDXGIKeyedMutex> currentKeyedMutex_;
    mutable ResourceId pendingResourceId_ = 0u;
    mutable ResourceId currentResourceId_ = 0u;
    mutable std::atomic<ULONGLONG> orbitFrameRequestedAt_{0u};
    mutable std::atomic<std::uint32_t> pendingExternalFrames_{0u};
    mutable std::size_t pendingSurfaceBytes_ = 0u;
    mutable ModelInfo pendingModelInfo_{};
    mutable ModelInfo currentModelInfo_{};
    mutable std::atomic<bool> externalActive_{false};
    mutable std::atomic<bool> hasWorkerEnvironment_{false};
    mutable std::atomic<std::uint8_t> modelEnvironmentPreset_{
        static_cast<std::uint8_t>(qiewer::preview::ModelEnvironmentPreset::Default)};
    mutable std::atomic<bool> modelWireframeEnabled_{false};
    mutable std::atomic<bool> modelXRayEnabled_{false};
    mutable std::atomic<std::size_t> externalSurfaceBytes_{0u};
    mutable std::atomic<unsigned> currentSurfaceWidth_{0u};
    mutable std::atomic<unsigned> currentSurfaceHeight_{0u};
    mutable std::atomic<std::uint64_t> currentSurfaceGeneration_{0u};
    std::atomic<unsigned> width_{1u};
    std::atomic<unsigned> height_{1u};
    std::atomic<std::uint64_t> currentGeneration_{0u};

    mutable std::mutex resizeMutex_;
    mutable std::optional<ResizeRequest> resizeRequest_;
    mutable std::optional<ResizeResult> resizeResult_;
    mutable std::uint64_t resizeSerial_ = 0u;
    mutable bool resizeDispatchPending_ = false;
    mutable std::atomic<bool> resizeInFlight_{false};
    std::function<void()> resizeWorkCallback_;
    HWND hostWindow_ = nullptr;

    mutable std::mutex renderRequestMutex_;
    std::function<void()> requestRenderCallback_;

    std::mutex budgetMutex_;
    fasticc::ResourceBudgetCoordinator* budgetCoordinator_ = nullptr;
    fasticc::ResourceBudgetOwnerId budgetOwnerId_ = 0u;
};

} // namespace fasticc::ipc::model3d
