#include "ai_neutral_document_adapter.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <utility>

namespace qiewer::aiedit {
namespace {

std::wstring KindLabel(AiNeutralNodeKind kind) {
    switch (kind) {
        case AiNeutralNodeKind::Group: return L"group";
        case AiNeutralNodeKind::Path: return L"path";
        case AiNeutralNodeKind::Text: return L"text";
        case AiNeutralNodeKind::Image: return L"image";
        case AiNeutralNodeKind::Gradient: return L"gradient";
        default: return L"unknown";
    }
}

fasticc::DocumentObjectKind ToDocumentKind(AiNeutralNodeKind kind) noexcept {
    switch (kind) {
        case AiNeutralNodeKind::Group: return fasticc::DocumentObjectKind::Group;
        case AiNeutralNodeKind::Text: return fasticc::DocumentObjectKind::Text;
        case AiNeutralNodeKind::Image: return fasticc::DocumentObjectKind::PlacedImage;
        default: return fasticc::DocumentObjectKind::Vector;
    }
}

void AddMetadata(fasticc::QiewerLayer& layer, std::wstring key, std::wstring value) {
    layer.metadata.push_back({std::move(key), std::move(value)});
}

std::wstring BoolText(bool value) {
    return value ? L"1" : L"0";
}

std::wstring ColorText(const AiColorRgba8& color) {
    if (!color.valid) return L"";
    return std::to_wstring(color.r) + L"," + std::to_wstring(color.g) + L"," +
        std::to_wstring(color.b) + L"," + std::to_wstring(color.a);
}

std::wstring BoundsText(const AiRectF& bounds) {
    if (!bounds.Valid()) return L"";
    return std::to_wstring(bounds.left) + L"," + std::to_wstring(bounds.bottom) + L"," +
        std::to_wstring(bounds.right) + L"," + std::to_wstring(bounds.top);
}

std::wstring ResourceUri(std::uint32_t pageIndex, std::uint64_t id) {
    return L"ai-neutral://page/" + std::to_wstring(pageIndex) +
        L"/object/" + std::to_wstring(id);
}

fasticc::QiewerLayer ToLayer(const AiNeutralNode& node, std::uint32_t pageIndex) {
    fasticc::QiewerLayer layer;
    layer.id = fasticc::ObjectId{node.id};
    layer.kind = ToDocumentKind(node.kind);
    layer.name = node.name;
    layer.visible = node.visible;
    layer.resource.uri = node.image.key.empty() ? ResourceUri(pageIndex, node.id) : node.image.key;
    if (!node.clipMask.maskKey.empty()) layer.mask.key = node.clipMask.maskKey;

    AddMetadata(layer, L"ai.neutral.kind", KindLabel(node.kind));
    AddMetadata(layer, L"ai.neutral.bounds", BoundsText(node.bounds));
    AddMetadata(layer, L"ai.source.page", std::to_wstring(node.provenance.pageIndex));
    AddMetadata(layer, L"ai.source.object_id", std::to_wstring(node.provenance.backendObjectId));
    AddMetadata(layer, L"ai.source.paint_order", std::to_wstring(node.provenance.paintOrder));
    AddMetadata(layer, L"ai.source.native_recovery",
        BoolText(node.provenance.source == AiNeutralSourceKind::NativeRecovery));
    AddMetadata(layer, L"ai.fallback.local_raster", BoolText(node.localRasterFallback));
    if (!node.fallbackReason.empty())
        AddMetadata(layer, L"ai.fallback.reason", node.fallbackReason);
    AddMetadata(layer, L"ai.path.points", std::to_wstring(node.path.points.size()));
    AddMetadata(layer, L"ai.text.runs", std::to_wstring(node.textRuns.size()));
    AddMetadata(layer, L"ai.style.fill", ColorText(node.style.fillColor));
    AddMetadata(layer, L"ai.style.stroke", ColorText(node.style.strokeColor));
    AddMetadata(layer, L"ai.style.stroke_width", std::to_wstring(node.style.strokeWidth));
    AddMetadata(layer, L"ai.style.gradient", BoolText(node.style.gradient));
    if (!node.clipMask.clipKey.empty())
        AddMetadata(layer, L"ai.clip.key", node.clipMask.clipKey);
    AddMetadata(layer, L"ai.clip_mask.detection_available", BoolText(node.clipMask.detectionAvailable));
    if (node.clipMask.knownUnsupported)
        AddMetadata(layer, L"ai.clip_mask.unsupported", L"1");

    layer.children.reserve(node.children.size());
    for (const auto& child : node.children)
        layer.children.push_back(ToLayer(child, pageIndex));
    return layer;
}

std::uint32_t CanvasDimension(float points) noexcept {
    if (!std::isfinite(points) || points <= 0.0f) return 1u;
    const double rounded = std::ceil(static_cast<double>(points));
    return static_cast<std::uint32_t>(std::min<double>(
        rounded, static_cast<double>(std::numeric_limits<std::uint32_t>::max())));
}

std::uint64_t HashDocumentId(const std::wstring& path, std::uint32_t pageIndex) noexcept {
    constexpr std::uint64_t offset = 1469598103934665603ull;
    constexpr std::uint64_t prime = 1099511628211ull;
    std::uint64_t value = offset;
    for (wchar_t ch : path) {
        value ^= static_cast<std::uint64_t>(static_cast<std::uint32_t>(ch));
        value *= prime;
    }
    value ^= static_cast<std::uint64_t>(pageIndex) + 1u;
    value *= prime;
    if (value == 0u) value = 1u;
    return value;
}

} // namespace

bool BuildQiewerDocumentShadow(const AiNeutralDocument& source,
                               std::uint32_t pageIndex,
                               fasticc::QiewerDocument& out) {
    if (pageIndex >= source.pages.size()) return false;
    const auto& page = source.pages[pageIndex];

    std::vector<fasticc::QiewerLayer> roots;
    roots.reserve(page.roots.size());
    for (const auto& root : page.roots)
        roots.push_back(ToLayer(root, page.pageIndex));

    std::vector<fasticc::DocumentMetadataEntry> metadata{
        {L"ai.shadow", L"neutral-import-v1"},
        {L"ai.source.path", source.sourcePath},
        {L"ai.page.index", std::to_wstring(page.pageIndex)},
        {L"ai.page.units", L"pdf-points"},
        {L"ai.page.artboard", BoundsText(page.artboardBounds)},
        {L"ai.stats.source_objects", std::to_wstring(page.stats.sourceObjectCount)},
        {L"ai.stats.normalized_objects", std::to_wstring(page.stats.normalizedObjectCount)},
        {L"ai.stats.empty_groups_removed", std::to_wstring(page.stats.removedEmptyGroupCount)},
        {L"ai.stats.duplicate_paths_merged", std::to_wstring(page.stats.mergedDuplicatePathCount)},
        {L"ai.stats.local_fallbacks", std::to_wstring(page.stats.localFallbackCount)},
    };

    out.BeginStructured(
        fasticc::DocumentId{HashDocumentId(source.sourcePath, page.pageIndex)},
        CanvasDimension(page.widthPoints),
        CanvasDimension(page.heightPoints),
        std::move(roots),
        std::move(metadata));
    return out.Active();
}

} // namespace qiewer::aiedit
