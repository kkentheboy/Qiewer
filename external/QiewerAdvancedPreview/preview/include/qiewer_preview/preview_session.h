#pragma once

#include <qiewer_preview/asset_loaders.h>
#include <qiewer_preview/preview_probe.h>
#include <qiewer_preview/preview_renderer.h>
#include <qiewer_preview/pbr/pbr_generator.h>
#include <qiewer_preview/pbr/pbr_preview_state.h>
#include <qiewer_preview/pbr/pbr_export.h>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace qiewer::preview {

enum class PreparedPreviewKind : std::uint8_t {
    None,
    Browse2D,
    AdvancedModel,
    AdvancedHdr360,
    AdvancedPbr,
    Environment,
};

struct PreparedPreview {
    PreparedPreviewKind kind = PreparedPreviewKind::None;
    std::uint64_t generation = 0;
    std::wstring sourcePath;
    std::wstring resolvedPath;
    std::wstring formatLabel;
    AdvancedPreviewMode targetMode = AdvancedPreviewMode::None;
    bool force360 = false;
    bool externalModelFrame = false;
    D3D11PreviewRenderer::PreparedModel model;
    // Model navigation can parse the current asset ahead of interaction while
    // intentionally deferring GPU allocation.  The parsed CPU model is moved
    // into the first realtime request and realized on the preview worker.
    std::shared_ptr<ModelData> deferredModel;
    std::shared_ptr<const ModelData> shadingSourceModel;
    D3D11PreviewRenderer::PreparedImage image;
    std::shared_ptr<pbr::Result> resolvedPbr;
    std::wstring pbrProjectName;
    PreviewShape pbrShape = PreviewShape::Sphere;

    PreparedPreview() = default;
    PreparedPreview(PreparedPreview&&) noexcept = default;
    PreparedPreview& operator=(PreparedPreview&&) noexcept = default;
    PreparedPreview(const PreparedPreview&) = delete;
    PreparedPreview& operator=(const PreparedPreview&) = delete;
};

enum class SessionPresentation : std::uint8_t {
    None,
    BrowsePreview2D,
    Advanced,
};

struct PreviewCommandEffect {
    bool redraw = false;
    bool exitRequested = false;
};

// PreviewSession is deliberately scheduler-free. It owns no worker threads and
// posts no messages. Qiewer calls Prepare* on its workers and Commit() on its UI
// thread after validating its own generation/latest-wins state.
class PreviewSession {
public:
    bool Initialize(NativeSurfaceHandle hostSurface, std::wstring& error);
    bool InitializeOffscreen(unsigned width, unsigned height, std::wstring& error) {
        return renderer_.InitializeOffscreen(width, height, error);
    }
    void Resize(unsigned width, unsigned height);

    PreviewProbeResult Probe(const std::wstring& path) const;

    bool DecodeBrowse2D(const std::wstring& path, Browse2DCpuPayload& outPayload,
                        std::wstring& error, const pbr::CancelFn& cancelled = {}) const;
    bool DecodeBrowse2DBounded(const std::wstring& path, std::uint32_t maximumEdge,
                               Browse2DCpuPayload& outPayload,
                               std::uint32_t& sourceWidth, std::uint32_t& sourceHeight,
                               std::wstring& error,
                               const pbr::CancelFn& cancelled = {}) const;
    bool PrepareFromCpu(const Browse2DCpuPayload& payload, std::uint64_t generation,
                        const std::wstring& sourcePath, PreparedPreview& out,
                        std::wstring& error) const;
    bool PrepareBrowse2D(const std::wstring& path, std::uint64_t generation,
                         PreparedPreview& out, std::wstring& error,
                         const pbr::CancelFn& cancelled = {}) const;
    bool PrepareAdvanced(const std::wstring& path, std::uint64_t generation,
                         AdvancedPreviewMode mode, PreparedPreview& out,
                         std::wstring& error, const pbr::CancelFn& cancelled = {},
                         bool forceSelectedAsBaseColor = false,
                         PreviewShape pbrShape = PreviewShape::Sphere,
                         bool deferModelGpuUpload = false,
                         unsigned maxTextureEdge = 0u,
                         bool deferHeavyTopology = false,
                         bool* outHadDownscaledTextures = nullptr) const;
    bool UpdateCommittedModelTextures(const std::vector<MaterialData>& materials) {
        return renderer_.UpdateCommittedModelTextures(materials);
    }
    bool RealizeDeferredModel(PreparedPreview& prepared, std::wstring& error,
                              const pbr::CancelFn& cancelled = {}) const;
    bool PrepareEnvironment(const std::wstring& sourcePath, std::uint64_t generation,
                            PreparedPreview& out, std::wstring& error,
                            const pbr::CancelFn& cancelled = {}) const;
    bool PrepareEnvironmentFile(const std::wstring& sourcePath, const std::wstring& environmentPath,
                                std::uint64_t generation, PreparedPreview& out,
                                std::wstring& error, const pbr::CancelFn& cancelled = {}) const;
    bool PrepareProceduralEnvironment(const std::wstring& sourcePath,
                                      ModelEnvironmentPreset preset,
                                      std::uint64_t generation,
                                      PreparedPreview& out,
                                      std::wstring& error) const;
    void ClearEnvironment() noexcept { renderer_.ClearEnvironment(); renderer_.SetEnvironmentEnabled(true); }

    // PR12 host-side import of a worker-owned render intermediate. The returned
    // PreparedPreview contains a GPU view only; model/texture source data remains
    // in the worker process.
    bool PrepareExternalModelFrame(
        HANDLE sharedHandle,
        unsigned width,
        unsigned height,
        const std::wstring& sourcePath,
        std::uint64_t generation,
        PreparedPreview& out,
        Microsoft::WRL::ComPtr<IDXGIKeyedMutex>& keyedMutex,
        std::wstring& error) const {
        out = {};
        D3D11PreviewRenderer::PreparedImage image;
        if (!renderer_.PrepareSharedFrame(sharedHandle, width, height, image, keyedMutex, error)) return false;
        out.kind = PreparedPreviewKind::AdvancedModel;
        out.generation = generation;
        out.sourcePath = sourcePath;
        out.resolvedPath = sourcePath;
        out.formatLabel = L"3D Worker";
        out.targetMode = AdvancedPreviewMode::Model3D;
        out.externalModelFrame = true;
        out.image = std::move(image);
        return true;
    }

    bool CommitExternalModelFrame(
        PreparedPreview&& prepared,
        std::uint64_t currentGeneration,
        const std::wstring& currentPath) {
        if (!prepared.externalModelFrame || prepared.kind != PreparedPreviewKind::AdvancedModel ||
            prepared.image.empty() || prepared.generation != currentGeneration ||
            !SamePath(prepared.sourcePath, currentPath)) {
            return false;
        }
        renderer_.CommitImage(std::move(prepared.image));
        activeMode_ = AdvancedPreviewMode::Model3D;
        shape_ = PreviewShape::Sphere;
        presentation_ = SessionPresentation::Advanced;
        committedPath_ = currentPath;
        return true;
    }

    bool CreateSharedOutput(
        Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture,
        Microsoft::WRL::ComPtr<IDXGIKeyedMutex>& keyedMutex,
        HANDLE& sharedHandle,
        std::wstring& error) const {
        return renderer_.CreateSharedOutput(texture, keyedMutex, sharedHandle, error);
    }

    bool PublishSharedOutput(
        ID3D11Texture2D* texture,
        IDXGIKeyedMutex* keyedMutex,
        std::wstring& error) const {
        return renderer_.PublishSharedOutput(texture, keyedMutex, error);
    }

    // Returns false for stale payloads. currentPath/currentGeneration are supplied
    // by the host; PreviewCore never guesses which file is current.
    bool Commit(PreparedPreview&& prepared, std::uint64_t currentGeneration,
                const std::wstring& currentPath);

    void LeaveAdvanced(bool clearContent = true);
    bool RestoreHdrBrowse2D();
    void ClearForNavigation();
    void RetireGpuPipeline() noexcept { renderer_.RetireGpuPipeline(); }
    bool ChangeShape(PreviewShape shape, std::wstring& error);
    void ApplyPbrPreviewState(const pbr::PreviewState& state) { pbrPreviewState_ = state; renderer_.ApplyPbrPreviewState(state); }
    const pbr::PreviewState& PbrPreviewState() const noexcept { return pbrPreviewState_; }
    bool SetModelMaterialPreview(ModelMaterialPreset preset) noexcept {
        return activeMode_ == AdvancedPreviewMode::Model3D && renderer_.SetModelMaterialPreview(preset);
    }
    ModelMaterialPreset ModelMaterialPreview() const noexcept { return renderer_.ModelMaterialPreview(); }
    bool HasOriginalModelMaterial() const noexcept {
        return activeMode_ == AdvancedPreviewMode::Model3D && renderer_.HasOriginalModelMaterial();
    }
    bool HasOriginalModelTexture() const noexcept {
        return activeMode_ == AdvancedPreviewMode::Model3D && renderer_.HasOriginalModelTexture();
    }
    ModelShadingMode ShadingMode() const noexcept { return renderer_.ShadingMode(); }
    std::uint16_t ShadingAngleDeg() const noexcept { return renderer_.ShadingAngleDeg(); }
    bool HasShadingTopology() const noexcept {
        return activeMode_ == AdvancedPreviewMode::Model3D &&
               activeShadingModel_ && activeShadingModel_->shadingTopology;
    }
    bool SetModelShadingMode(ModelShadingMode mode, std::uint16_t angleDeg,
                             std::wstring& error,
                             const shading::Cancel& cancelled = {});
    pbr::Params PbrGeneratorParams() const;
    void SetPbrGeneratorParams(const pbr::Params& params);
    const std::shared_ptr<pbr::Result>& ResolvedPbr() const noexcept { return resolvedPbr_; }
    const std::wstring& PbrProjectName() const noexcept { return pbrProjectName_; }
    PreviewCommandEffect Execute(PreviewCommand command);

    void Orbit(float dx, float dy) { renderer_.Orbit(dx, dy); }
    void Roll(float dx) { renderer_.Roll(dx); }
    void ResetRoll() noexcept { renderer_.ResetRoll(); }
    void OrbitLight(float dx, float dy);
    void Pan(float dx, float dy) { renderer_.Pan(dx, dy); }
    void Zoom(float wheelDelta) { renderer_.Zoom(wheelDelta); }
    void AdjustFocalLength(float wheelDelta) { renderer_.AdjustFocalLength(wheelDelta); }
    void FitBrowse2D() { if (presentation_ == SessionPresentation::BrowsePreview2D) renderer_.FitImage2D(); }
    void ActualBrowse2D() { if (presentation_ == SessionPresentation::BrowsePreview2D) renderer_.SetImageActualSize(); }
    bool ToggleBrowse2DFitAndActual(int x, int y) { return presentation_ == SessionPresentation::BrowsePreview2D && renderer_.ToggleImageFitAndActual(x, y); }
    // Promote an already-decoded eligible HDR browse surface into the realtime
    // 360 presentation without decoding/uploading the same image a second time.
    bool PromoteBrowse2DToHdr360();
    bool FocusAtScreen(int x, int y) { return renderer_.FocusAtScreen(x, y); }
    bool SetBrowse2DPresentationRect(const RECT& rect) {
        return Browse2DActive() && renderer_.SetImage2DPresentationRect(rect);
    }
    bool Wireframe() const noexcept { return renderer_.Wireframe(); }
    bool XRay() const noexcept { return renderer_.XRay(); }
    void Render() { renderer_.Render(); }
    void DrawExternalFrame() { renderer_.Render(false); }
    void PresentExternalFrame() { renderer_.PresentExternalFrame(); }

    AdvancedPreviewMode ActiveMode() const noexcept { return activeMode_; }
    PreviewShape Shape() const noexcept { return shape_; }
    SessionPresentation Presentation() const noexcept { return presentation_; }
    bool HasRenderableContent() const noexcept { return presentation_ != SessionPresentation::None; }
    bool Browse2DActive() const noexcept { return presentation_ == SessionPresentation::BrowsePreview2D; }
    bool SurfaceShouldBeVisible() const noexcept { return HasRenderableContent(); }
    PreviewToolbarProfile ToolbarProfile() const noexcept { return ToolbarProfileForMode(activeMode_); }
    const D3D11PreviewRenderer& Renderer() const noexcept { return renderer_; }

private:
    static bool SamePath(const std::wstring& a, const std::wstring& b);

    D3D11PreviewRenderer renderer_;
    D3D11PreviewRenderer::FlatImagePresentation hdrBrowseBeforeObservation_;
    AdvancedPreviewMode activeMode_ = AdvancedPreviewMode::None;
    PreviewShape shape_ = PreviewShape::Sphere;
    SessionPresentation presentation_ = SessionPresentation::None;
    std::wstring committedPath_;
    mutable std::mutex pbrParamsMutex_;
    pbr::Params pbrGeneratorParams_ = pbr::DefaultParams();
    pbr::PreviewState pbrPreviewState_ = pbr::DefaultPreviewState();
    std::shared_ptr<pbr::Result> resolvedPbr_;
    std::wstring pbrProjectName_;
    std::shared_ptr<const ModelData> activeShadingModel_;
    std::optional<shading::Cache> activeShadingCache_;
};

} // namespace qiewer::preview
