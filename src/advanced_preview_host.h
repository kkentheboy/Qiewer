#pragma once

#include <windows.h>

#include <qiewer_preview/preview_session.h>
#include "file_identity.h"
#include "ipc/model_worker_preview_bridge.h"
#include "path_utils.h"
#include "qiewer_preview_route.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace fasticc {

// Qiewer-owned integration runtime. PreviewCore remains scheduler/window agnostic;
// this adapter reuses Qiewer's path + generation as the only commit authority and
// keeps at most one pending request so rapid navigation cannot build a work queue.
class AdvancedPreviewHost {
public:
    enum class CompletionKind : std::uint8_t {
        Probe,
        Browse2D,
        Advanced,
        Environment,
        Export,
    };

    struct ParentOverlayOcclusion {
        RECT rect{};
        int cornerRadiusPx = 0;
    };

    struct Completion {
        CompletionKind kind = CompletionKind::Probe;
        std::wstring path;
        std::uint64_t generation = 0;
        qiewer::preview::AdvancedPreviewMode requestedMode = qiewer::preview::AdvancedPreviewMode::None;
        qiewer::preview::PreviewProbeResult probe{};
        bool hasProbe = false;
        bool success = false;
        bool stageOnly = false;
        bool nearbyEnvironment = false;
        std::optional<qiewer::preview::ModelEnvironmentPreset> environmentPreset;
        // Browse2D may publish a real low-resolution target frame first and
        // then atomically upgrade the same generation to viewport quality.
        bool browseViewportReady = true;
        UINT sourceWidth = 0u;
        UINT sourceHeight = 0u;
        std::uint64_t serial = 0;
        std::wstring error;
        // Captured by the background owner. The UI compares this with its
        // read-only snapshot so commit never needs synchronous file I/O.
        FileIdentityRecord identity{};
        qiewer::preview::PreparedPreview prepared{};
    };

    AdvancedPreviewHost() { bridge_.BindResourceBudget(&resourceBudgetCoordinator_); }
    AdvancedPreviewHost(const AdvancedPreviewHost&) = delete;
    AdvancedPreviewHost& operator=(const AdvancedPreviewHost&) = delete;
    ~AdvancedPreviewHost();

    void Initialize(HWND owner, HINSTANCE instance, UINT completionMessage);
    // Register the host's bottom-most 2D Flip-Model backdrop child HWND (when
    // active) so the 3D/PreviewCore child stays directly above it instead of
    // dropping behind it on Resize/RefreshSurfaceVisibility.
    void SetBackdropWindow(HWND backdrop) noexcept;
    // A process-level coordinator may replace the host-owned default later. The
    // bridge always unregisters from the previous coordinator before rebinding.
    void BindResourceBudget(ResourceBudgetCoordinator* coordinator) { bridge_.BindResourceBudget(coordinator); }
    void RequestStop() noexcept;
    void Shutdown() noexcept;

    void OnCurrentFileChanged(
        const std::wstring& path,
        std::uint64_t generation,
        bool preserveVisibleSurface = false);
    void RequestProbe(const std::wstring& path, std::uint64_t generation);
    bool EnsureSurface(const RECT& viewport, std::wstring& error);
    bool RequestBrowse2D(
        const std::wstring& path,
        std::uint64_t generation,
        const FileIdentityRecord& identity = {},
        std::uint32_t viewportWidth = 0u,
        std::uint32_t viewportHeight = 0u);
    // Speculative neighbour warmup uses the same PreviewCore worker/retained
    // owner as foreground Browse2D. It never prepares GPU state or commits a
    // presentation; a later foreground request reuses the retained CPU payload.
    bool RequestBrowse2DStage(
        const std::wstring& path,
        std::uint64_t generation,
        const FileIdentityRecord& identity = {},
        std::uint32_t viewportWidth = 0u,
        std::uint32_t viewportHeight = 0u);
    bool Browse2DStageInFlight(const std::wstring& path) const;
    std::optional<Completion> TakeRetainedWorkCompletion();
    void CancelBrowse2DStage();

    struct Browse2DRetainedRecord {
        LogicalPathKey key;
        std::wstring path;
        FileIdentityRecord identity{};
        qiewer::preview::Browse2DCpuPayload payload{};
        std::size_t cpuBytes = 0;
        std::uint32_t sourceWidth = 0;
        std::uint32_t sourceHeight = 0;
        std::uint64_t lastUse = 0;
    };

    void SetIdentityResolver(std::function<FileIdentityRecord(const std::wstring&)> resolver) {
        identityResolver_ = std::move(resolver);
    }
    void SetKeyResolver(std::function<LogicalPathKey(const std::wstring&)> resolver) {
        keyResolver_ = std::move(resolver);
    }
    void SetPathPolicyPublisher(std::function<void(const LogicalPathKey&)> publisher) {
        pathPolicyPublisher_ = std::move(publisher);
    }
    LogicalPathKey MakeKey(const std::wstring& path) const;
    std::size_t Retained2DCpuBytes() const;
    std::size_t Retained2DRecordCount() const;
    std::shared_ptr<const qiewer::preview::HdrImageData> RetainedHdrPixels(
        const std::wstring& path, const FileIdentityRecord& identity) const;
    void SetMaxRetained2DRecords(std::size_t count);
    void SetMaxRetained2DCpuBytes(std::size_t bytes);
    void InvalidateRetained2D(const std::wstring& path);
    void ClearRetained2D();
#ifndef NDEBUG
    // Test-only owner seam. Production insertion remains worker-owned; this
    // lets the retained-record tests exercise eviction without a D3D window.
    void StoreRetained2DForTest(const std::wstring& path, const FileIdentityRecord& identity,
                                const qiewer::preview::Browse2DCpuPayload& payload);
#endif
    void SetInitialViewportSize(const RECT& viewport) noexcept {
        const unsigned w = static_cast<unsigned>(std::max<LONG>(1, viewport.right - viewport.left));
        const unsigned h = static_cast<unsigned>(std::max<LONG>(1, viewport.bottom - viewport.top));
        bridge_.SetInitialViewportSize(w, h);
    }
    bool RequestAdvanced(const std::wstring& path, std::uint64_t generation,
                         qiewer::preview::AdvancedPreviewMode mode,
                         bool forceSelectedAsBaseColor = false,
                         qiewer::preview::PreviewShape pbrShape = qiewer::preview::PreviewShape::Sphere,
                         bool stageOnly = false,
                         bool allowDeferredSurface = false);
    bool HasStagedAdvanced(std::uint64_t currentGeneration, const std::wstring& currentPath) const;
    void RequestEnvironment(const std::wstring& path, std::uint64_t generation);
    void RequestEnvironmentFile(const std::wstring& sourcePath, const std::wstring& environmentPath,
                                std::uint64_t generation);
    void RequestEnvironmentPreset(const std::wstring& sourcePath,
                                  qiewer::preview::ModelEnvironmentPreset preset,
                                  std::uint64_t generation);

    bool ApplyCompletion(Completion& completion, std::uint64_t currentGeneration,
                         const std::wstring& currentPath,
                         const FileIdentityRecord& currentIdentity = {},
                         bool presentImmediately = true);
    bool CompletionStillCurrent(const Completion& completion, std::uint64_t currentGeneration,
                                const std::wstring& currentPath,
                                const FileIdentityRecord& currentIdentity = {}) const;
    bool CompletionSerialStillCurrent(const Completion& completion) const noexcept {
        return completion.serial != 0u &&
            completion.serial == workSerial_.load(std::memory_order_acquire);
    }

    void Resize(const RECT& viewport, bool allowGpuResize = true,
                const RECT* browse2DPresentationRect = nullptr);
    // The D3D swap-chain is a child HWND. Parent-painted chrome/HUD would otherwise
    // be hidden behind that child even when child-HWND controls are ordered above it.
    // Exclude all parent-painted overlay footprints from the child region so parent
    // D2D and child D3D compose into one visible surface.
    void SetParentOverlayOcclusions(const std::vector<ParentOverlayOcclusion>& parentOverlays);
    void SetParentOverlayOcclusion(const RECT* parentRect, int cornerRadiusPx = 0);
    void RefreshSurfaceVisibility();
    void HideSurface();
    void LeaveAdvanced(bool restoreHdrBrowse2D = false);

    qiewer::preview::PreviewButtonState ButtonState() const { return bridge_.ButtonState(); }
    qiewer::preview::PreviewToolbarProfile ToolbarProfile() const { return bridge_.ToolbarProfile(); }
    qiewer::preview::AdvancedPreviewMode ActiveMode() const { return bridge_.ActiveMode(); }
    bool Browse2DActive() const { return bridge_.Browse2DActive(); }
    bool Browse2DImageBounds(RECT& bounds) const;
    void PresentBrowse2DInRect(RECT rect, bool forceRender = false);
    bool PromoteBrowse2DToHdr360();
    bool InteractiveContentActive() const { return bridge_.InteractiveContentActive(); }
    bool AdvancedActive() const { return bridge_.AdvancedActive(); }
    bool SurfaceReady() const noexcept { return surfaceReady_; }
    bool ModelWorkerAvailable() const noexcept {
        return fasticc::ipc::model3d::ModelWorkerClient::WorkerExecutableAvailable();
    }
    bool HasEnvironment() const { return bridge_.HasEnvironment(); }
    qiewer::preview::ModelEnvironmentPreset CurrentModelEnvironmentPreset() const noexcept {
        return bridge_.CurrentModelEnvironmentPreset();
    }
    bool WireframeEnabled() const noexcept { return bridge_.WireframeEnabled(); }
    bool XRayEnabled() const noexcept { return bridge_.XRayEnabled(); }
    qiewer::preview::PreviewShape CurrentPbrShape() const noexcept { return bridge_.Shape(); }
    bool Hdr360ViewEnabled() const noexcept { return bridge_.Hdr360ViewEnabled(); }
    bool SurfaceVisible() const noexcept;
    HWND SurfaceWindow() const noexcept { return surface_; }

    qiewer::preview::PreviewCommandEffect Execute(qiewer::preview::PreviewCommand command);
    void ApplyPbrPreviewState(const qiewer::preview::pbr::PreviewState& state);
    void SetPbrGeneratorParams(const qiewer::preview::pbr::Params& params);
    qiewer::preview::pbr::Params PbrGeneratorParams() const { return bridge_.PbrGeneratorParams(); }
    qiewer::preview::pbr::PreviewState PbrPreviewState() const { return bridge_.PbrPreviewState(); }
    const std::wstring& PbrProjectName() const noexcept { return bridge_.PbrProjectName(); }
    bool HasResolvedPbrMapSet() const noexcept { return static_cast<bool>(bridge_.ResolvedPbrMapSet()); }
    bool HasResolvedPbrMap(qiewer::preview::pbr::Map map) const noexcept {
        const auto& result = bridge_.ResolvedPbrMapSet();
        if (!result) return false;
        switch (map) {
            case qiewer::preview::pbr::Map::Diffuse: return !result->diffuse.Empty();
            case qiewer::preview::pbr::Map::Normal: return !result->normal.Empty();
            case qiewer::preview::pbr::Map::Roughness: return !result->roughness.Empty();
            case qiewer::preview::pbr::Map::Metallic: return !result->metallic.Empty();
            case qiewer::preview::pbr::Map::Ao: return !result->ao.Empty();
            case qiewer::preview::pbr::Map::Height: return !result->height.Empty();
            default: return false;
        }
    }
    void RequestPbrRegenerate();
    bool RequestPbrExportZip(const std::wstring& outputPath, qiewer::preview::pbr::ExportOptions options);
    bool RequestPbrExportSingle(const std::wstring& outputPath, qiewer::preview::pbr::Map map,
                                qiewer::preview::pbr::ExportFormat format, int jpegQuality = 90);
    bool PbrExportBusy() const noexcept { return exportBusy_.load(std::memory_order_acquire); }
    void Orbit(float dx, float dy);
    void Roll(float dx);
    void ResetRoll();
    bool SubmitModelOrbit(float dx, float dy) { return bridge_.SubmitModelOrbit(dx, dy); }
    bool SubmitModelRoll(float dx) { return bridge_.SubmitModelRoll(dx); }
    auto CurrentModelInfo() const { return bridge_.CurrentModelInfo(); }
    bool HasOriginalModelMaterial() const {
        return ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D &&
            bridge_.CurrentModelInfo().hasOriginalMaterial;
    }
    qiewer::preview::ModelMaterialPreset ModelMaterialPreview() const {
        return ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D
            ? bridge_.CurrentModelInfo().materialPreset : qiewer::preview::ModelMaterialPreset::Gray;
    }
    bool SetModelMaterialPreview(qiewer::preview::ModelMaterialPreset preset);
    qiewer::preview::ModelShadingMode ModelShadingMode() const {
        return ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D
            ? bridge_.CurrentModelInfo().shadingMode : qiewer::preview::ModelShadingMode::Original;
    }
    std::uint16_t ModelShadingAngleDeg() const {
        return ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D
            ? bridge_.CurrentModelInfo().shadingAngleDeg : qiewer::preview::kDefaultModelShadingAngleDeg;
    }
    bool HasModelShadingTopology() const {
        return ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D &&
            bridge_.CurrentModelInfo().shadingAvailable;
    }
    bool SetModelShading(qiewer::preview::ModelShadingMode mode,
                         std::uint16_t angleDeg = qiewer::preview::kDefaultModelShadingAngleDeg);
    bool ModelOrbitFramePending() const noexcept { return bridge_.ModelOrbitFramePending(); }
    void PollModelOrbitFrame() { bridge_.PollModelOrbitFrame(); }
    void OrbitLight(float dx, float dy);
    void Pan(float dx, float dy);
    void Zoom(float delta);
    void AdjustFocalLength(float delta);
    void FitBrowse2D();
    void ActualBrowse2D();
    bool ToggleBrowse2DFitAndActual(int x, int y);
    bool FocusAtScreen(int x, int y);
    void Render();

private:
    enum class WorkKind : std::uint8_t {
        Probe,
        Browse2D,
        Advanced,
        Environment,
    };
    struct WorkRequest {
        WorkKind kind = WorkKind::Probe;
        std::wstring path;
        std::uint64_t generation = 0;
        qiewer::preview::AdvancedPreviewMode mode = qiewer::preview::AdvancedPreviewMode::None;
        std::uint64_t serial = 0;
        bool forceSelectedAsBaseColor = false;
        std::wstring auxiliaryPath;
        qiewer::preview::PreviewShape pbrShape = qiewer::preview::PreviewShape::Sphere;
        std::optional<qiewer::preview::ModelEnvironmentPreset> environmentPreset;
        bool stageOnly = false;
        std::optional<qiewer::preview::PreparedPreview> stagedPrepared;
        FileIdentityRecord identity{};
        std::uint32_t viewportWidth = 0u;
        std::uint32_t viewportHeight = 0u;
        qiewer::preview::ModelMaterialPreset materialPreset = qiewer::preview::ModelMaterialPreset::Gray;
        std::uint64_t materialSerial = 0u;
        qiewer::preview::ModelShadingMode shadingMode = qiewer::preview::ModelShadingMode::Original;
        std::uint16_t shadingAngleDeg = qiewer::preview::kDefaultModelShadingAngleDeg;
        std::uint64_t shadingSerial = 0u;
    };

    void TrimRetained2DLocked();
    void StoreRetained2D(
        const std::wstring& path,
        const FileIdentityRecord& identity,
        const qiewer::preview::Browse2DCpuPayload& payload,
        std::uint32_t sourceWidth = 0u,
        std::uint32_t sourceHeight = 0u);
    FileIdentityRecord ResolveWorkerIdentity(const WorkRequest& request) const;
    static FileIdentityRecord QueryWorkerIdentity(const std::wstring& path);
    LogicalPathKey CurrentPathKeySnapshot() const;
    void EraseRetained2DLocked(const LogicalPathKey& key);

    static LRESULT CALLBACK SurfaceWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    bool EnsureWorker();
    bool Queue(WorkRequest request);
    void RetainWorkCompletion(Completion completion);
    void WorkerMain();
    bool SameCurrent(const std::wstring& path, std::uint64_t generation) const;
    void ApplyParentOverlayOcclusion();
    void ResetAppliedParentOverlayOcclusion();
    std::optional<HWND> ResolveSurfaceInsertAfter() const noexcept;

    HWND owner_ = nullptr;
    HINSTANCE instance_ = nullptr;
    UINT completionMessage_ = 0;
    HWND surface_ = nullptr;
    HWND backdrop_ = nullptr;
    bool surfaceReady_ = false;
    bool initialized_ = false;
    // During DeferredPreview2D -> DeferredPreview2D navigation the child keeps
    // the last complete swap-chain frame visible until the target generation
    // commits. Bridge source authority is still invalidated immediately.
    bool preserveVisibleSurfaceUntilCommit_ = false;
    // Keep requested holes in owner-client coordinates. Applied holes are
    // surface-local and are rebuilt whenever the D3D child moves or resizes.
    std::vector<ParentOverlayOcclusion> parentOverlayRequested_;
    std::vector<ParentOverlayOcclusion> parentOverlayApplied_;
    LONG parentOverlaySurfaceWidth_ = 0;
    LONG parentOverlaySurfaceHeight_ = 0;
    bool parentOverlayOcclusionActive_ = false;
    std::wstring currentPath_;
    std::uint64_t currentGeneration_ = 0;

    // This is the current production composition root for the isolated 3D
    // surface budget. It is declared before bridge_ so bridge_ unregisters while
    // the coordinator is still alive during destruction.
    ResourceBudgetCoordinator resourceBudgetCoordinator_;
    ipc::model3d::ModelWorkerPreviewBridge bridge_;

    mutable std::mutex workMutex_;
    std::condition_variable workCv_;
    std::optional<WorkRequest> pending_;
    std::optional<WorkRequest> pendingMaterial_;
    std::atomic<std::uint64_t> materialSerial_{0u};
    std::optional<WorkRequest> pendingShading_;
    std::atomic<std::uint64_t> shadingSerial_{0u};
    std::optional<Completion> retainedWorkCompletion_;
    bool pendingResizeWork_ = false; // existing executor, coalesced independently of navigation work
    // Protected by workMutex_. Prevent the 180 ms settled timer from restarting
    // the exact same speculative PreviewCore decode while it is still running.
    std::wstring activeBrowse2DStagePath_;
    std::thread worker_;
    std::atomic<bool> stop_{false};
    std::atomic<std::uint64_t> workSerial_{0};
    bool pbrForceSelectedAsBaseColor_ = false;
    std::optional<Completion> stagedAdvanced_;

    mutable std::mutex exportThreadMutex_;
    std::thread exportThread_;
    std::atomic<bool> exportBusy_{false};

    std::function<FileIdentityRecord(const std::wstring&)> identityResolver_;
    std::function<LogicalPathKey(const std::wstring&)> keyResolver_;
    std::function<void(const LogicalPathKey&)> pathPolicyPublisher_;
    mutable std::mutex currentStateMutex_;
    LogicalPathKey currentPathKey_;
    mutable std::mutex retainedMutex_;
    std::unordered_map<LogicalPathKey, Browse2DRetainedRecord> retained2D_;
    std::uint64_t retainedLastUseCounter_ = 0;
    // Keep enough recent non-current HDR/EXR proxies for a +/-2 browse hot ring.
    // The byte budget remains the hard owner limit.
    std::size_t maxRetainedNonCurrent_ = 4;
    std::size_t maxRetainedCpuBytes_ = 192u * 1024u * 1024u;
    std::size_t currentRetainedCpuBytes_ = 0;
};

} // namespace fasticc
