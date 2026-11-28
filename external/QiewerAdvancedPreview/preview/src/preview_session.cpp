#include <qiewer_preview/preview_session.h>

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <utility>

namespace qiewer::preview {
namespace {
std::wstring Normalized(const std::wstring& path) {
    std::error_code ec;
    std::filesystem::path p(path);
    auto absolute = std::filesystem::absolute(p, ec);
    std::wstring s = (ec ? p : absolute).lexically_normal().wstring();
#ifdef _WIN32
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(std::towlower(c));
    });
#endif
    return s;
}
} // namespace

bool PreviewSession::SamePath(const std::wstring& a, const std::wstring& b) {
    return Normalized(a) == Normalized(b);
}

bool PreviewSession::Initialize(NativeSurfaceHandle hostSurface, std::wstring& error) {
    return renderer_.Initialize(hostSurface, error);
}

void PreviewSession::Resize(unsigned width, unsigned height) {
    renderer_.Resize(width, height);
}

PreviewProbeResult PreviewSession::Probe(const std::wstring& path) const {
    return ProbeFileLightweight(path);
}

bool PreviewSession::DecodeBrowse2D(const std::wstring& path, Browse2DCpuPayload& outPayload,
                                    std::wstring& error, const pbr::CancelFn& cancelled) const {
    outPayload = {};
    const auto ext = ProbeExtensionOnly(path);
    if (ext.browsePolicy != BrowseLoadPolicy::DeferredPreview2D) {
        error = L"当前文件不属于 PreviewCore 的二维延迟解码路径。";
        return false;
    }
    if (ext.sourceKind == PreviewSourceKind::PreviewHdr2D) {
        auto image = std::make_shared<HdrImageData>();
        std::wstring label;
        if (!LoadHdrImage(path, *image, label, error, cancelled)) return false;
        outPayload.kind = Browse2DCpuPayload::Kind::Hdr;
        outPayload.formatLabel = label;
        outPayload.hdr = std::move(image);
        return true;
    } else if (ext.sourceKind == PreviewSourceKind::PreviewTexture2D) {
        TextureImagePtr image;
        if (!LoadTexturePreview(path, image, error)) return false;
        outPayload.kind = Browse2DCpuPayload::Kind::Texture;
        outPayload.formatLabel = ext.formatLabel;
        outPayload.texture = std::move(image);
        return true;
    } else {
        error = L"PreviewCore 二维路由不支持当前格式。";
        return false;
    }
}

bool PreviewSession::DecodeBrowse2DBounded(
    const std::wstring& path, std::uint32_t maximumEdge,
    Browse2DCpuPayload& outPayload,
    std::uint32_t& sourceWidth, std::uint32_t& sourceHeight,
    std::wstring& error, const pbr::CancelFn& cancelled) const {
    outPayload = {};
    sourceWidth = 0u;
    sourceHeight = 0u;
    const auto ext = ProbeExtensionOnly(path);
    if (ext.browsePolicy != BrowseLoadPolicy::DeferredPreview2D ||
        ext.sourceKind != PreviewSourceKind::PreviewHdr2D) {
        error = L"当前文件不属于 HDR/EXR 二维有界解码路径。";
        return false;
    }

    auto image = std::make_shared<HdrImageData>();
    std::wstring label;
    int decodedSourceWidth = 0;
    int decodedSourceHeight = 0;
    if (!LoadHdrImageBounded(path, maximumEdge, *image,
                             decodedSourceWidth, decodedSourceHeight,
                             label, error, cancelled)) {
        return false;
    }
    sourceWidth = static_cast<std::uint32_t>(std::max(0, decodedSourceWidth));
    sourceHeight = static_cast<std::uint32_t>(std::max(0, decodedSourceHeight));
    outPayload.kind = Browse2DCpuPayload::Kind::Hdr;
    outPayload.formatLabel = std::move(label);
    outPayload.hdr = std::move(image);
    return true;
}

bool PreviewSession::PrepareFromCpu(const Browse2DCpuPayload& payload, std::uint64_t generation,
                                    const std::wstring& sourcePath, PreparedPreview& out,
                                    std::wstring& error) const {
    out = {};
    if (payload.empty()) {
        error = L"CPU payload 为空。";
        return false;
    }
    out.kind = PreparedPreviewKind::Browse2D;
    out.generation = generation;
    out.sourcePath = sourcePath;
    out.formatLabel = payload.formatLabel;

    if (payload.kind == Browse2DCpuPayload::Kind::Hdr && payload.hdr) {
        if (!renderer_.PrepareHdr(*payload.hdr, true, out.image, error)) return false;
    } else if (payload.kind == Browse2DCpuPayload::Kind::Texture && payload.texture) {
        if (!renderer_.PrepareLdrImage(payload.texture, out.image, error)) return false;
    } else {
        error = L"未知或不支持的 CPU payload 类型。";
        return false;
    }
    return true;
}

bool PreviewSession::PrepareBrowse2D(const std::wstring& path, std::uint64_t generation,
                                     PreparedPreview& out, std::wstring& error,
                                     const pbr::CancelFn& cancelled) const {
    Browse2DCpuPayload payload;
    if (!DecodeBrowse2D(path, payload, error, cancelled)) return false;
    return PrepareFromCpu(payload, generation, path, out, error);
}

bool PreviewSession::PrepareAdvanced(const std::wstring& path, std::uint64_t generation,
                                     AdvancedPreviewMode mode, PreparedPreview& out,
                                     std::wstring& error, const pbr::CancelFn& cancelled,
                                     bool forceSelectedAsBaseColor,
                                     PreviewShape pbrShape,
                                     bool deferModelGpuUpload) const {
    out = {};
    out.generation = generation;
    out.sourcePath = path;
    out.targetMode = mode;

    if (mode == AdvancedPreviewMode::Model3D) {
        if (cancelled && cancelled()) { error = L"模型加载已取消。"; return false; }
        ModelData model;
        if (!LoadModelAsset(path, model, error)) return false;
        if (cancelled && cancelled()) { error = L"模型加载已取消。"; return false; }
        out.kind = PreparedPreviewKind::AdvancedModel;
        out.formatLabel = model.formatLabel;
        out.textureSummary = optimize::AnalyzeModelTextures(model);
        if (deferModelGpuUpload) {
            try {
                out.deferredModel = std::make_shared<ModelData>(std::move(model));
            } catch (const std::bad_alloc&) {
                error = L"模型后台准备内存不足。";
                return false;
            }
            return true;
        }
        if (!renderer_.PrepareModel(model, out.model, error)) return false;
        if (cancelled && cancelled()) { out.model = {}; error = L"模型加载已取消。"; return false; }
        return true;
    }
    if (mode == AdvancedPreviewMode::PbrMaterial) {
        ModelData model;
        pbr::Params generatorParams;
        {
            std::lock_guard<std::mutex> lock(pbrParamsMutex_);
            generatorParams = pbrGeneratorParams_;
        }
        if (!LoadPbrMaterialPreview(path, pbrShape, model, error, generatorParams, cancelled,
                                    &out.resolvedPbr, forceSelectedAsBaseColor)) return false;
        out.pbrProjectName = model.materialSetName;
        out.pbrShape = pbrShape;
        if (!renderer_.PrepareModel(model, out.model, error)) return false;
        out.kind = PreparedPreviewKind::AdvancedPbr;
        out.formatLabel = L"PBR";
        return true;
    }
    if (mode == AdvancedPreviewMode::Hdr360) {
        HdrImageData image;
        if (!LoadHdrImage(path, image, out.formatLabel, error, cancelled)) return false;

        // Hdr360 is an explicit user action. A valid HDR/EXR/PIC may therefore be
        // inspected in 360 even when the file has no ENVMAP_LATLONG tag and is not
        // close to 2:1. Normal browsing still stays in 2D because this opt-in is
        // applied only on the explicit Advanced path.
        if (!image.explicitEquirectangular && !image.suggestedEquirectangular) {
            image.suggestedEquirectangular = true;
        }
        if (!renderer_.PrepareHdr(image, true, out.image, error)) return false;
        out.kind = PreparedPreviewKind::AdvancedHdr360;
        out.force360 = true;
        return true;
    }

    error = L"未指定高级预览模式。";
    return false;
}


bool PreviewSession::RealizeDeferredModel(PreparedPreview& prepared, std::wstring& error,
                                          const pbr::CancelFn& cancelled) const {
    if (prepared.kind != PreparedPreviewKind::AdvancedModel || !prepared.deferredModel) {
        return !prepared.model.empty();
    }
    if (cancelled && cancelled()) { error = L"模型加载已取消。"; return false; }
    D3D11PreviewRenderer::PreparedModel gpuModel;
    if (!renderer_.PrepareModel(*prepared.deferredModel, gpuModel, error)) return false;
    if (cancelled && cancelled()) { error = L"模型加载已取消。"; return false; }
    prepared.model = std::move(gpuModel);
    prepared.deferredModel.reset();
    return true;
}

bool PreviewSession::PrepareModelFromData(const ModelData& model, std::uint64_t generation,
                                          const std::wstring& sourcePath, PreparedPreview& out,
                                          std::wstring& error) const {
    out = {};
    out.kind = PreparedPreviewKind::AdvancedModel;
    out.generation = generation;
    out.sourcePath = sourcePath;
    out.formatLabel = model.formatLabel;
    out.targetMode = AdvancedPreviewMode::Model3D;
    out.textureSummary = optimize::AnalyzeModelTextures(model);
    return renderer_.PrepareModel(model, out.model, error);
}

bool PreviewSession::ReplaceModelPreservingView(PreparedPreview&& prepared, std::uint64_t currentGeneration,
                                                const std::wstring& currentPath) {
    if (prepared.kind != PreparedPreviewKind::AdvancedModel || prepared.model.empty() ||
        prepared.generation != currentGeneration || !SamePath(prepared.sourcePath, currentPath)) {
        return false;
    }
    renderer_.CommitModelPreservingViewAndEnvironment(std::move(prepared.model));
    activeMode_ = AdvancedPreviewMode::Model3D;
    presentation_ = SessionPresentation::Advanced;
    committedPath_ = currentPath;
    return true;
}

bool PreviewSession::PrepareEnvironment(const std::wstring& sourcePath, std::uint64_t generation,
                                        PreparedPreview& out, std::wstring& error,
                                        const pbr::CancelFn& cancelled) const {
    out = {};
    HdrImageData image;
    std::wstring resolved;
    if (!LoadNearbyEnvironmentImage(sourcePath, image, resolved, error, cancelled)) {
        if (error.empty()) error = L"同目录中未找到可用的经纬度 HDRI。";
        return false;
    }
    if (!renderer_.PrepareHdr(image, true, out.image, error)) return false;
    out.kind = PreparedPreviewKind::Environment;
    out.generation = generation;
    out.sourcePath = sourcePath;
    out.resolvedPath = std::move(resolved);
    out.formatLabel = L"HDRI";
    return true;
}

bool PreviewSession::PrepareEnvironmentFile(const std::wstring& sourcePath,
                                            const std::wstring& environmentPath,
                                            std::uint64_t generation,
                                            PreparedPreview& out,
                                            std::wstring& error,
                                            const pbr::CancelFn& cancelled) const {
    out = {};
    HdrImageData image;
    std::wstring formatLabel;
    if (!LoadHdrImage(environmentPath, image, formatLabel, error, cancelled)) return false;
    if (!image.explicitEquirectangular && !image.suggestedEquirectangular) {
        error = L"选择的 HDR/EXR 不是可确认的经纬度环境图。";
        return false;
    }
    if (!renderer_.PrepareHdr(image, true, out.image, error)) return false;
    out.kind = PreparedPreviewKind::Environment;
    out.generation = generation;
    out.sourcePath = sourcePath;
    out.resolvedPath = environmentPath;
    out.formatLabel = formatLabel;
    return true;
}

bool PreviewSession::Commit(PreparedPreview&& prepared, std::uint64_t currentGeneration,
                            const std::wstring& currentPath) {
    if (prepared.generation != currentGeneration || !SamePath(prepared.sourcePath, currentPath)) return false;

    switch (prepared.kind) {
        case PreparedPreviewKind::Browse2D:
            renderer_.CommitImage(std::move(prepared.image));
            activeMode_ = AdvancedPreviewMode::None;
            presentation_ = SessionPresentation::BrowsePreview2D;
            break;
        case PreparedPreviewKind::AdvancedModel:
            if (prepared.model.empty()) return false;
            renderer_.CommitModel(std::move(prepared.model));
            activeMode_ = AdvancedPreviewMode::Model3D;
            shape_ = PreviewShape::Sphere;
            presentation_ = SessionPresentation::Advanced;
            break;
        case PreparedPreviewKind::AdvancedPbr:
            if (activeMode_ == AdvancedPreviewMode::PbrMaterial && SamePath(committedPath_, currentPath))
                renderer_.CommitModelPreservingViewAndEnvironment(std::move(prepared.model));
            else
                renderer_.CommitModel(std::move(prepared.model));
            activeMode_ = AdvancedPreviewMode::PbrMaterial;
            shape_ = prepared.pbrShape;
            pbrPreviewState_.shape = prepared.pbrShape;
            resolvedPbr_ = std::move(prepared.resolvedPbr);
            pbrProjectName_ = std::move(prepared.pbrProjectName);
            renderer_.ApplyPbrPreviewState(pbrPreviewState_);
            presentation_ = SessionPresentation::Advanced;
            break;
        case PreparedPreviewKind::AdvancedHdr360:
            if (prepared.image.empty()) return false;
            if (presentation_ == SessionPresentation::BrowsePreview2D && SamePath(committedPath_, currentPath))
                hdrBrowseBeforeObservation_ = renderer_.CaptureFlatImage();
            renderer_.CommitImage(std::move(prepared.image));
            renderer_.SetHdr360(true);
            activeMode_ = AdvancedPreviewMode::Hdr360;
            presentation_ = SessionPresentation::Advanced;
            break;
        case PreparedPreviewKind::Environment:
            if (activeMode_ != AdvancedPreviewMode::Model3D && activeMode_ != AdvancedPreviewMode::PbrMaterial) return false;
            renderer_.CommitEnvironment(std::move(prepared.image));
            if (activeMode_ == AdvancedPreviewMode::Model3D) renderer_.SetEnvironmentEnabled(true);
            return true;
        default:
            return false;
    }
    committedPath_ = currentPath;
    return true;
}

bool PreviewSession::RestoreHdrBrowse2D() {
    if (activeMode_ != AdvancedPreviewMode::Hdr360 || hdrBrowseBeforeObservation_.image.empty()) return false;
    renderer_.RestoreFlatImage(std::exchange(hdrBrowseBeforeObservation_, {}));
    activeMode_ = AdvancedPreviewMode::None;
    presentation_ = SessionPresentation::BrowsePreview2D;
    return true;
}

void PreviewSession::LeaveAdvanced(bool clearContent) {
    hdrBrowseBeforeObservation_ = {};
    activeMode_ = AdvancedPreviewMode::None;
    if (clearContent) {
        renderer_.ClearContent();
        presentation_ = SessionPresentation::None;
        committedPath_.clear();
        resolvedPbr_.reset();
        pbrProjectName_.clear();
    } else if (presentation_ == SessionPresentation::Advanced) {
        presentation_ = SessionPresentation::None;
    }
}

void PreviewSession::ClearForNavigation() {
    hdrBrowseBeforeObservation_ = {};
    renderer_.ClearContent();
    activeMode_ = AdvancedPreviewMode::None;
    presentation_ = SessionPresentation::None;
    committedPath_.clear();
    resolvedPbr_.reset();
    pbrProjectName_.clear();
}

bool PreviewSession::PromoteBrowse2DToHdr360() {
    if (activeMode_ == AdvancedPreviewMode::Hdr360 &&
        presentation_ == SessionPresentation::Advanced && renderer_.Hdr360()) {
        return true;
    }
    if (presentation_ != SessionPresentation::BrowsePreview2D || !renderer_.Can360()) return false;

    // Promotion reuses the exact GPU image committed by Browse2D. Reset only
    // after Can360() succeeds so a rejected promotion cannot disturb the user's
    // current 2D zoom/pan state.
    hdrBrowseBeforeObservation_ = renderer_.CaptureFlatImage();
    renderer_.ResetView();
    renderer_.SetHdr360(true);
    if (!renderer_.Hdr360()) return false;
    activeMode_ = AdvancedPreviewMode::Hdr360;
    presentation_ = SessionPresentation::Advanced;
    return true;
}


pbr::Params PreviewSession::PbrGeneratorParams() const {
    std::lock_guard<std::mutex> lock(pbrParamsMutex_);
    return pbrGeneratorParams_;
}

void PreviewSession::SetPbrGeneratorParams(const pbr::Params& params) {
    std::lock_guard<std::mutex> lock(pbrParamsMutex_);
    pbrGeneratorParams_ = params;
}

bool PreviewSession::ChangeShape(PreviewShape shape, std::wstring& error) {
    if (activeMode_ != AdvancedPreviewMode::PbrMaterial) return false;
    ModelData geometry = BuildPreviewGeometry(shape);
    if (!renderer_.SetGeometry(geometry, error)) return false;
    shape_ = shape;
    pbrPreviewState_.shape = shape;
    return true;
}

void PreviewSession::OrbitLight(float dx, float dy) {
    renderer_.OrbitLight(dx, dy);
    if (activeMode_ == AdvancedPreviewMode::PbrMaterial) {
        pbrPreviewState_.lightRotationDeg += dx * 0.008f * 57.29577951308232f;
    }
}

PreviewCommandEffect PreviewSession::Execute(PreviewCommand command) {
    PreviewCommandEffect out{};
    switch (command) {
        case PreviewCommand::Exit: out.exitRequested = true; break;
        case PreviewCommand::Open: break; // host owns the native file-open action
        case PreviewCommand::Fit: renderer_.FitModel(); out.redraw = true; break;
        case PreviewCommand::Reset:
            renderer_.ResetView();
            if (activeMode_ == AdvancedPreviewMode::PbrMaterial) renderer_.ApplyPbrPreviewState(pbrPreviewState_);
            out.redraw = true;
            break;
        case PreviewCommand::ToggleEnvironment:
            renderer_.SetEnvironmentEnabled(!renderer_.EnvironmentEnabled()); out.redraw = true; break;
        case PreviewCommand::ToggleWireframe:
            renderer_.SetWireframe(!renderer_.Wireframe()); out.redraw = true; break;
        case PreviewCommand::ToggleSmoothShading:
            if (activeMode_ == AdvancedPreviewMode::Model3D) {
                renderer_.ToggleSmoothShading();
                out.redraw = true;
            }
            break;
        case PreviewCommand::ToggleHdr360: renderer_.ToggleHdr360(); out.redraw = true; break;
        case PreviewCommand::ShapeSphere:
        case PreviewCommand::ShapePlane:
        case PreviewCommand::ShapeCube:
        case PreviewCommand::ShapeCylinder: {
            const auto shape = command == PreviewCommand::ShapeSphere ? PreviewShape::Sphere :
                               command == PreviewCommand::ShapePlane ? PreviewShape::Plane :
                               command == PreviewCommand::ShapeCube ? PreviewShape::Cube : PreviewShape::Cylinder;
            std::wstring error;
            if (ChangeShape(shape, error)) out.redraw = true;
            break;
        }
    }
    return out;
}

} // namespace qiewer::preview
