#pragma once

#include <windows.h>

#include <qiewer_preview/preview_session.h>
#include "ipc/model_worker_preview_bridge.h"
#include "qiewer_preview_route.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace fasticc {

// Qiewer-owned integration runtime. PreviewCore remains scheduler/window agnostic;
// this adapter reuses Qiewer's path + generation as the only commit authority and
// keeps at most one pending request so rapid navigation cannot build a work queue.
class AdvancedPreviewHost {
public:
    enum class CompletionKind : std::uint8_t { Probe, Browse2D, Advanced, Environment, Export };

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
        std::uint64_t serial = 0;
        std::wstring error;
        qiewer::preview::PreparedPreview prepared{};
    };

    AdvancedPreviewHost() { bridge_.BindResourceBudget(&resourceBudgetCoordinator_); }
    AdvancedPreviewHost(const AdvancedPreviewHost&) = delete;
    AdvancedPreviewHost& operator=(const AdvancedPreviewHost&) = delete;
    ~AdvancedPreviewHost();

    void Initialize(HWND owner, HINSTANCE instance, UINT completionMessage);
    // A process-level coordinator may replace the host-owned default later. The
    // bridge always unregisters from the previous coordinator before rebinding.
    void BindResourceBudget(ResourceBudgetCoordinator* coordinator) { bridge_.BindResourceBudget(coordinator); }
    void RequestStop() noexcept;
    void Shutdown() noexcept;

    void OnCurrentFileChanged(const std::wstring& path, std::uint64_t generation);
    void RequestProbe(const std::wstring& path, std::uint64_t generation);
    bool EnsureSurface(const RECT& viewport, std::wstring& error);
    void RequestBrowse2D(const std::wstring& path, std::uint64_t generation);
    void RequestAdvanced(const std::wstring& path, std::uint64_t generation,
                         qiewer::preview::AdvancedPreviewMode mode,
                         bool forceSelectedAsBaseColor = false,
                         qiewer::preview::PreviewShape pbrShape = qiewer::preview::PreviewShape::Sphere,
                         bool stageOnly = false);
    bool HasStagedAdvanced(std::uint64_t currentGeneration, const std::wstring& currentPath) const;
    void RequestEnvironment(const std::wstring& path, std::uint64_t generation);
    void RequestEnvironmentFile(const std::wstring& sourcePath, const std::wstring& environmentPath,
                                std::uint64_t generation);

    bool ApplyCompletion(Completion& completion, std::uint64_t currentGeneration,
                         const std::wstring& currentPath);
    bool CompletionStillCurrent(const Completion& completion, std::uint64_t currentGeneration,
                                const std::wstring& currentPath) const;

    void Resize(const RECT& viewport, bool allowGpuResize = true);
    // The D3D swap-chain is a child HWND. Parent-painted chrome/HUD would otherwise
    // be hidden behind that child even when child-HWND controls are ordered above it.
    // Exclude all parent-painted overlay footprints from the child region so parent
    // D2D and child D3D compose into one visible surface.
    void SetParentOverlayOcclusions(const std::vector<ParentOverlayOcclusion>& parentOverlays);
    void SetParentOverlayOcclusion(const RECT* parentRect, int cornerRadiusPx = 0);
    void RefreshSurfaceVisibility();
    void HideSurface();
    void LeaveAdvanced();

    qiewer::preview::PreviewButtonState ButtonState() const { return bridge_.ButtonState(); }
    qiewer::preview::PreviewToolbarProfile ToolbarProfile() const { return bridge_.ToolbarProfile(); }
    qiewer::preview::AdvancedPreviewMode ActiveMode() const { return bridge_.ActiveMode(); }
    bool Browse2DActive() const { return bridge_.Browse2DActive(); }
    bool PromoteBrowse2DToHdr360();
    bool InteractiveContentActive() const { return bridge_.InteractiveContentActive(); }
    bool AdvancedActive() const { return bridge_.AdvancedActive(); }
    bool SurfaceReady() const noexcept { return surfaceReady_; }
    bool HasEnvironment() const { return bridge_.HasEnvironment(); }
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
    void OrbitLight(float dx, float dy);
    void Pan(float dx, float dy);
    void Zoom(float delta);
    void FitBrowse2D();
    void ActualBrowse2D();
    bool ToggleBrowse2DFitAndActual(int x, int y);
    bool FocusAtScreen(int x, int y);
    void Render();

private:
    enum class WorkKind : std::uint8_t { Probe, Browse2D, Advanced, Environment };
    struct WorkRequest {
        WorkKind kind = WorkKind::Probe;
        std::wstring path;
        std::uint64_t generation = 0;
        qiewer::preview::AdvancedPreviewMode mode = qiewer::preview::AdvancedPreviewMode::None;
        std::uint64_t serial = 0;
        bool forceSelectedAsBaseColor = false;
        std::wstring auxiliaryPath;
        qiewer::preview::PreviewShape pbrShape = qiewer::preview::PreviewShape::Sphere;
        bool stageOnly = false;
        std::optional<qiewer::preview::PreparedPreview> stagedPrepared;
    };

    static LRESULT CALLBACK SurfaceWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    bool EnsureWorker();
    void Queue(WorkRequest request);
    void WorkerMain();
    bool SameCurrent(const std::wstring& path, std::uint64_t generation) const;
    void ApplyParentOverlayOcclusion();
    void ResetAppliedParentOverlayOcclusion();

    HWND owner_ = nullptr;
    HINSTANCE instance_ = nullptr;
    UINT completionMessage_ = 0;
    HWND surface_ = nullptr;
    bool surfaceReady_ = false;
    bool initialized_ = false;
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
    std::thread worker_;
    std::atomic<bool> stop_{false};
    std::atomic<std::uint64_t> workSerial_{0};
    bool pbrForceSelectedAsBaseColor_ = false;
    std::optional<Completion> stagedAdvanced_;

    mutable std::mutex exportThreadMutex_;
    std::thread exportThread_;
    std::atomic<bool> exportBusy_{false};
};

} // namespace fasticc