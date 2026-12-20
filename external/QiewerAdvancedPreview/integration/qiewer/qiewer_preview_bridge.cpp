#include "qiewer_preview_bridge.h"

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <utility>

namespace qiewer::integration {
namespace {
std::wstring NormalizePath(const std::wstring& path) {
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

bool QiewerPreviewBridge::SamePath(const std::wstring& a, const std::wstring& b) {
    return NormalizePath(a) == NormalizePath(b);
}

bool QiewerPreviewBridge::AttachSurface(qiewer::preview::NativeSurfaceHandle surface, std::wstring& error) {
    return session_.Initialize(surface, error);
}

void QiewerPreviewBridge::OnCurrentFileChanged(const std::wstring& path, std::uint64_t generation) {
    if (!SamePath(path, currentPath_) || generation != generation_) session_.ClearForNavigation();
    currentPath_ = path;
    generation_ = generation;
    probe_ = {};
    probe_.path = path;
    const auto ext = qiewer::preview::ProbeExtensionOnly(path);
    probe_.sourceKind = ext.sourceKind;
    probe_.browsePolicy = ext.browsePolicy;
    probe_.formatLabel = ext.formatLabel;
    probe_.capabilities = ext.sourceKind == qiewer::preview::PreviewSourceKind::ModelAsset
        ? qiewer::preview::PreviewCapability::Model3D : qiewer::preview::PreviewCapability::None;
}

qiewer::preview::PreviewProbeResult QiewerPreviewBridge::ProbeCurrentLightweight() const {
    return ProbeLightweight(currentPath_);
}

qiewer::preview::PreviewProbeResult QiewerPreviewBridge::ProbeLightweight(const std::wstring& path) const {
    return qiewer::preview::ProbeFileLightweight(path);
}

bool QiewerPreviewBridge::DecodeBrowse2DFor(const std::wstring& path,
                                            qiewer::preview::Browse2DCpuPayload& outPayload,
                                            std::wstring& error,
                                            const qiewer::preview::pbr::CancelFn& cancelled) const {
    return session_.DecodeBrowse2D(path, outPayload, error, cancelled);
}

bool QiewerPreviewBridge::DecodeBrowse2DBoundedFor(
    const std::wstring& path, std::uint32_t maximumEdge,
    qiewer::preview::Browse2DCpuPayload& outPayload,
    std::uint32_t& sourceWidth, std::uint32_t& sourceHeight,
    std::wstring& error,
    const qiewer::preview::pbr::CancelFn& cancelled) const {
    return session_.DecodeBrowse2DBounded(
        path, maximumEdge, outPayload, sourceWidth, sourceHeight, error, cancelled);
}

bool QiewerPreviewBridge::PrepareFromCpuFor(const qiewer::preview::Browse2DCpuPayload& payload,
                                            std::uint64_t generation,
                                            const std::wstring& sourcePath,
                                            qiewer::preview::PreparedPreview& out,
                                            std::wstring& error) const {
    return session_.PrepareFromCpu(payload, generation, sourcePath, out, error);
}

bool QiewerPreviewBridge::PrepareBrowse2DFor(const std::wstring& path, std::uint64_t generation,
                                               qiewer::preview::PreparedPreview& out,
                                               std::wstring& error,
                                               const qiewer::preview::pbr::CancelFn& cancelled) const {
    return session_.PrepareBrowse2D(path, generation, out, error, cancelled);
}

bool QiewerPreviewBridge::PrepareAdvancedFor(const std::wstring& path, std::uint64_t generation,
                                               qiewer::preview::AdvancedPreviewMode mode,
                                               qiewer::preview::PreparedPreview& out,
                                               std::wstring& error,
                                               const qiewer::preview::pbr::CancelFn& cancelled,
                                               bool forceSelectedAsBaseColor,
                                               qiewer::preview::PreviewShape pbrShape,
                                               bool deferModelGpuUpload) const {
    if (mode == qiewer::preview::AdvancedPreviewMode::None) {
        error = L"没有选择高级预览模式。";
        return false;
    }
    if (!(forceSelectedAsBaseColor && mode == qiewer::preview::AdvancedPreviewMode::PbrMaterial)) {
        const auto probe = ProbeLightweight(path);
        const auto button = qiewer::preview::BuildPreviewButtonState(
            probe, qiewer::preview::AdvancedPreviewMode::None);
        if (!button.enabled || button.preferredMode != mode) {
            error = L"当前文件尚未识别出对应的高级预览能力。";
            return false;
        }
    }
    return session_.PrepareAdvanced(path, generation, mode, out, error, cancelled,
                                    forceSelectedAsBaseColor, pbrShape, deferModelGpuUpload);
}

bool QiewerPreviewBridge::RealizePreparedForCommit(qiewer::preview::PreparedPreview& prepared,
                                                     std::wstring& error,
                                                     const qiewer::preview::pbr::CancelFn& cancelled) const {
    return session_.RealizeDeferredModel(prepared, error, cancelled);
}

bool QiewerPreviewBridge::PrepareEnvironmentFor(const std::wstring& path, std::uint64_t generation,
                                                  qiewer::preview::PreparedPreview& out,
                                                  std::wstring& error,
                                                  const qiewer::preview::pbr::CancelFn& cancelled) const {
    return session_.PrepareEnvironment(path, generation, out, error, cancelled);
}

bool QiewerPreviewBridge::PrepareEnvironmentFileFor(const std::wstring& sourcePath,
                                                      const std::wstring& environmentPath,
                                                      std::uint64_t generation,
                                                      qiewer::preview::PreparedPreview& out,
                                                      std::wstring& error,
                                                      const qiewer::preview::pbr::CancelFn& cancelled) const {
    return session_.PrepareEnvironmentFile(sourcePath, environmentPath, generation, out, error, cancelled);
}

bool QiewerPreviewBridge::PrepareProceduralEnvironmentFor(const std::wstring& sourcePath,
                                                           qiewer::preview::ModelEnvironmentPreset preset,
                                                           std::uint64_t generation,
                                                           qiewer::preview::PreparedPreview& out,
                                                           std::wstring& error) const {
    return session_.PrepareProceduralEnvironment(sourcePath, preset, generation, out, error);
}

bool QiewerPreviewBridge::ApplyProbe(qiewer::preview::PreviewProbeResult probe,
                                     std::uint64_t currentGeneration,
                                     const std::wstring& currentPath) {
    if (currentGeneration != generation_ || !SamePath(currentPath, currentPath_) ||
        !SamePath(probe.path, currentPath_)) return false;
    probe_ = std::move(probe);
    return true;
}

bool QiewerPreviewBridge::PrepareBrowse2D(qiewer::preview::PreparedPreview& out,
                                          std::wstring& error) const {
    return PrepareBrowse2DFor(currentPath_, generation_, out, error);
}

bool QiewerPreviewBridge::PrepareAdvanced(qiewer::preview::AdvancedPreviewMode mode,
                                          qiewer::preview::PreparedPreview& out,
                                          std::wstring& error) const {
    return PrepareAdvancedFor(currentPath_, generation_, mode, out, error);
}

bool QiewerPreviewBridge::PrepareEnvironment(qiewer::preview::PreparedPreview& out,
                                             std::wstring& error) const {
    if (!AdvancedActive()) {
        error = L"只有模型/PBR预览激活后才加载环境图。";
        return false;
    }
    return PrepareEnvironmentFor(currentPath_, generation_, out, error);
}

bool QiewerPreviewBridge::Commit(qiewer::preview::PreparedPreview&& prepared,
                                 std::uint64_t currentGeneration,
                                 const std::wstring& currentPath) {
    if (currentGeneration != generation_ || !SamePath(currentPath, currentPath_)) return false;
    return session_.Commit(std::move(prepared), currentGeneration, currentPath);
}

qiewer::preview::PreviewButtonState QiewerPreviewBridge::ButtonState() const {
    return qiewer::preview::BuildPreviewButtonState(probe_, session_.ActiveMode());
}

const std::vector<qiewer::preview::PreviewToolbarAction>& QiewerPreviewBridge::ToolbarActions() const {
    return qiewer::preview::ToolbarActions(session_.ToolbarProfile());
}

qiewer::preview::PreviewCommandEffect QiewerPreviewBridge::Execute(qiewer::preview::PreviewCommand command) {
    auto effect = session_.Execute(command);
    if (effect.exitRequested) LeaveAdvanced();
    return effect;
}

void QiewerPreviewBridge::LeaveAdvanced() {
    session_.LeaveAdvanced(true);
}

void QiewerPreviewBridge::ClearForNavigation() {
    session_.ClearForNavigation();
}

} // namespace qiewer::integration
