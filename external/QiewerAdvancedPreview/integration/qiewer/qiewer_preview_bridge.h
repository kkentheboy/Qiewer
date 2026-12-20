#pragma once

#include <qiewer_preview/preview_session.h>
#include "qiewer_preview_route.h"
#include <cstdint>
#include <string>
#include <vector>

namespace qiewer::integration {

// Thin state adapter for Qiewer. It owns no scheduler and no native window.
// Qiewer remains the authority for file navigation, generation counters,
// worker queues, UI-thread dispatch, child-window show/hide, and shutdown.
class QiewerPreviewBridge {
public:
    bool AttachSurface(qiewer::preview::NativeSurfaceHandle surface, std::wstring& error);
    void Resize(unsigned width, unsigned height) { session_.Resize(width, height); }

    void OnCurrentFileChanged(const std::wstring& path, std::uint64_t generation);
    qiewer::preview::PreviewProbeResult ProbeCurrentLightweight() const;
    // Worker-safe adapters: capture path + Qiewer generation at dispatch time
    // instead of reading mutable UI-thread current state while decoding.
    qiewer::preview::PreviewProbeResult ProbeLightweight(const std::wstring& path) const;
    bool DecodeBrowse2DFor(const std::wstring& path,
                           qiewer::preview::Browse2DCpuPayload& outPayload,
                           std::wstring& error,
                           const qiewer::preview::pbr::CancelFn& cancelled = {}) const;
    bool DecodeBrowse2DBoundedFor(const std::wstring& path, std::uint32_t maximumEdge,
                                  qiewer::preview::Browse2DCpuPayload& outPayload,
                                  std::uint32_t& sourceWidth, std::uint32_t& sourceHeight,
                                  std::wstring& error,
                                  const qiewer::preview::pbr::CancelFn& cancelled = {}) const;
    bool PrepareFromCpuFor(const qiewer::preview::Browse2DCpuPayload& payload,
                           std::uint64_t generation,
                           const std::wstring& sourcePath,
                           qiewer::preview::PreparedPreview& out,
                           std::wstring& error) const;
    bool PrepareBrowse2DFor(const std::wstring& path, std::uint64_t generation,
                            qiewer::preview::PreparedPreview& out, std::wstring& error,
                            const qiewer::preview::pbr::CancelFn& cancelled = {}) const;
    bool PrepareAdvancedFor(const std::wstring& path, std::uint64_t generation,
                            qiewer::preview::AdvancedPreviewMode mode,
                            qiewer::preview::PreparedPreview& out, std::wstring& error,
                            const qiewer::preview::pbr::CancelFn& cancelled = {},
                            bool forceSelectedAsBaseColor = false,
                            qiewer::preview::PreviewShape pbrShape = qiewer::preview::PreviewShape::Sphere,
                            bool deferModelGpuUpload = false) const;
    bool RealizePreparedForCommit(qiewer::preview::PreparedPreview& prepared, std::wstring& error,
                                  const qiewer::preview::pbr::CancelFn& cancelled = {}) const;
    bool PrepareEnvironmentFor(const std::wstring& path, std::uint64_t generation,
                               qiewer::preview::PreparedPreview& out, std::wstring& error,
                               const qiewer::preview::pbr::CancelFn& cancelled = {}) const;
    bool PrepareEnvironmentFileFor(const std::wstring& sourcePath, const std::wstring& environmentPath,
                                   std::uint64_t generation, qiewer::preview::PreparedPreview& out,
                                   std::wstring& error, const qiewer::preview::pbr::CancelFn& cancelled = {}) const;
    bool PrepareProceduralEnvironmentFor(const std::wstring& sourcePath,
                                         qiewer::preview::ModelEnvironmentPreset preset,
                                         std::uint64_t generation,
                                         qiewer::preview::PreparedPreview& out,
                                         std::wstring& error) const;
    void ClearEnvironment() noexcept { session_.ClearEnvironment(); }
    bool ApplyProbe(qiewer::preview::PreviewProbeResult probe, std::uint64_t currentGeneration,
                    const std::wstring& currentPath);

    bool PrepareBrowse2D(qiewer::preview::PreparedPreview& out, std::wstring& error) const;
    bool PrepareAdvanced(qiewer::preview::AdvancedPreviewMode mode,
                         qiewer::preview::PreparedPreview& out, std::wstring& error) const;
    bool PrepareEnvironment(qiewer::preview::PreparedPreview& out, std::wstring& error) const;
    bool Commit(qiewer::preview::PreparedPreview&& prepared, std::uint64_t currentGeneration,
                const std::wstring& currentPath);

    bool PrepareExternalModelFrame(
        HANDLE sharedHandle,
        unsigned width,
        unsigned height,
        const std::wstring& sourcePath,
        std::uint64_t generation,
        qiewer::preview::PreparedPreview& out,
        Microsoft::WRL::ComPtr<IDXGIKeyedMutex>& keyedMutex,
        std::wstring& error) const {
        return session_.PrepareExternalModelFrame(
            sharedHandle, width, height, sourcePath, generation, out, keyedMutex, error);
    }
    bool CommitExternalModelFrame(
        qiewer::preview::PreparedPreview&& prepared,
        std::uint64_t currentGeneration,
        const std::wstring& currentPath) {
        return session_.CommitExternalModelFrame(std::move(prepared), currentGeneration, currentPath);
    }

    qiewer::preview::PreviewButtonState ButtonState() const;
    qiewer::preview::PreviewToolbarProfile ToolbarProfile() const { return session_.ToolbarProfile(); }
    const std::vector<qiewer::preview::PreviewToolbarAction>& ToolbarActions() const;
    qiewer::preview::PreviewCommandEffect Execute(qiewer::preview::PreviewCommand command);
    void ApplyPbrPreviewState(const qiewer::preview::pbr::PreviewState& state) { session_.ApplyPbrPreviewState(state); }
    const qiewer::preview::pbr::PreviewState& PbrPreviewState() const noexcept { return session_.PbrPreviewState(); }
    void SetPbrGeneratorParams(const qiewer::preview::pbr::Params& params) { session_.SetPbrGeneratorParams(params); }
    qiewer::preview::pbr::Params PbrGeneratorParams() const { return session_.PbrGeneratorParams(); }
    const std::shared_ptr<qiewer::preview::pbr::Result>& ResolvedPbrMapSet() const noexcept { return session_.ResolvedPbr(); }
    const std::wstring& PbrProjectName() const noexcept { return session_.PbrProjectName(); }
    qiewer::preview::PreviewShape Shape() const noexcept { return session_.Shape(); }
    bool Hdr360ViewEnabled() const noexcept { return session_.Renderer().Hdr360(); }

    void LeaveAdvanced();
    bool RestoreHdrBrowse2D() { return session_.RestoreHdrBrowse2D(); }
    void ClearForNavigation();
    bool SurfaceShouldBeVisible() const { return session_.SurfaceShouldBeVisible(); }
    bool HasEnvironment() const { return session_.Renderer().HasEnvironment(); }
    bool WireframeEnabled() const noexcept { return session_.Wireframe(); }
    bool XRayEnabled() const noexcept { return session_.XRay(); }
    bool Browse2DActive() const { return session_.Browse2DActive(); }
    bool Browse2DImageBounds(RECT& bounds) const {
        return Browse2DActive() && session_.Renderer().Image2DBounds(bounds);
    }
    bool SetBrowse2DPresentationRect(const RECT& rect) { return session_.SetBrowse2DPresentationRect(rect); }
    bool InteractiveContentActive() const { return Browse2DActive() || AdvancedActive(); }
    bool AdvancedActive() const { return session_.ActiveMode() != qiewer::preview::AdvancedPreviewMode::None; }
    qiewer::preview::AdvancedPreviewMode ActiveMode() const { return session_.ActiveMode(); }

    void Orbit(float dx, float dy) { session_.Orbit(dx, dy); }
    void Roll(float dx) { session_.Roll(dx); }
    void ResetRoll() noexcept { session_.ResetRoll(); }
    void OrbitLight(float dx, float dy) { session_.OrbitLight(dx, dy); }
    void Pan(float dx, float dy) { session_.Pan(dx, dy); }
    void Zoom(float delta) { session_.Zoom(delta); }
    void AdjustFocalLength(float delta) { session_.AdjustFocalLength(delta); }
    void FitBrowse2D() { session_.FitBrowse2D(); }
    void ActualBrowse2D() { session_.ActualBrowse2D(); }
    bool ToggleBrowse2DFitAndActual(int x, int y) { return session_.ToggleBrowse2DFitAndActual(x, y); }
    bool PromoteBrowse2DToHdr360() { return session_.PromoteBrowse2DToHdr360(); }
    bool FocusAtScreen(int x, int y) { return session_.FocusAtScreen(x, y); }
    void Render() { session_.Render(); }
    void DrawExternalFrame() { session_.DrawExternalFrame(); }
    void PresentExternalFrame() { session_.PresentExternalFrame(); }

    const std::wstring& CurrentPath() const { return currentPath_; }
    std::uint64_t CurrentGeneration() const { return generation_; }
    const qiewer::preview::PreviewProbeResult& CurrentProbe() const { return probe_; }

private:
    static bool SamePath(const std::wstring& a, const std::wstring& b);

    qiewer::preview::PreviewSession session_;
    std::wstring currentPath_;
    std::uint64_t generation_ = 0;
    qiewer::preview::PreviewProbeResult probe_{};
};

} // namespace qiewer::integration
