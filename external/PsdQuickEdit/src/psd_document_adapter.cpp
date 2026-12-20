#include "psd_document_adapter.h"

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace qiewer::psdbackend {
namespace {

std::wstring Utf8ToWide(std::string_view text) {
    if (text.empty()) return {};
    const int inputLength = static_cast<int>(text.size());
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), inputLength, nullptr, 0);
    if (count <= 0) {
        count = MultiByteToWideChar(CP_UTF8, 0, text.data(), inputLength, nullptr, 0);
    }
    if (count <= 0) {
        std::wstring fallback;
        fallback.reserve(text.size());
        for (unsigned char ch : text) fallback.push_back(static_cast<wchar_t>(ch));
        return fallback;
    }
    std::wstring wide(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), inputLength, wide.data(), count);
    return wide;
}

fasticc::DocumentBlendMode MapBlendMode(const std::string& blend) noexcept {
    if (blend == "mul " || blend == "mul") return fasticc::DocumentBlendMode::Multiply;
    if (blend == "scrn") return fasticc::DocumentBlendMode::Screen;
    if (blend == "over") return fasticc::DocumentBlendMode::Overlay;
    return fasticc::DocumentBlendMode::Normal;
}

void AppendMetadata(std::vector<fasticc::DocumentMetadataEntry>& target,
                    std::wstring key,
                    std::wstring value) {
    target.push_back(fasticc::DocumentMetadataEntry{std::move(key), std::move(value)});
}

std::wstring LayerResourceUri(const LayerRecord& source) {
    if (source.kind == LayerKind::SmartObject) {
        std::wstring identity = Utf8ToWide(source.smartObjectId);
        if (identity.empty()) identity = std::to_wstring(source.stackIndex);
        return L"psd-current://smart-object/" + identity;
    }
    return L"psd-current://layer/" + std::to_wstring(source.stackIndex);
}

fasticc::DocumentObjectKind MapKind(const LayerRecord& source) noexcept {
    switch (source.kind) {
    case LayerKind::Group: return fasticc::DocumentObjectKind::Group;
    case LayerKind::Text: return fasticc::DocumentObjectKind::Text;
    case LayerKind::Shape: return fasticc::DocumentObjectKind::Vector;
    case LayerKind::SmartObject: return fasticc::DocumentObjectKind::PlacedImage;
    case LayerKind::Raster:
    case LayerKind::Empty:
    case LayerKind::AdjustmentOrFill:
    case LayerKind::Unknown:
    default: return fasticc::DocumentObjectKind::Raster;
    }
}

fasticc::QiewerLayer ConvertLayer(const LayerRecord& source) {
    fasticc::QiewerLayer layer;
    layer.id = fasticc::ObjectId{source.stableId ? source.stableId : static_cast<std::uint64_t>(source.stackIndex) + 1u};
    layer.kind = MapKind(source);
    layer.name = Utf8ToWide(source.nameUtf8);
    layer.visible = source.visible;
    layer.blendMode = MapBlendMode(source.blendMode);
    layer.opacity = source.opacity;

    if (source.kind != LayerKind::Group && source.kind != LayerKind::Empty) {
        layer.resource.uri = LayerResourceUri(source);
    }
    if (source.pixelMask || source.vectorMask) {
        layer.mask.key = L"psd-current://mask/" + std::to_wstring(source.stackIndex);
    }

    AppendMetadata(layer.metadata, L"psd.stack_index", std::to_wstring(source.stackIndex));
    AppendMetadata(layer.metadata, L"psd.blend_mode", Utf8ToWide(source.blendMode));
    AppendMetadata(layer.metadata, L"psd.clipping", std::to_wstring(source.clipping));
    if (source.bounds.valid) {
        AppendMetadata(layer.metadata, L"psd.bounds",
                       std::to_wstring(source.bounds.left) + L"," +
                       std::to_wstring(source.bounds.top) + L"," +
                       std::to_wstring(source.bounds.right) + L"," +
                       std::to_wstring(source.bounds.bottom));
    }
    if (source.pixelMask) AppendMetadata(layer.metadata, L"psd.pixel_mask", L"1");
    if (const auto& mask = source.metadata.user_mask ? source.metadata.user_mask : source.metadata.real_mask) {
        AppendMetadata(layer.metadata, L"psd.pixel_mask.relative", mask->relative_to_layer ? L"1" : L"0");
        AppendMetadata(layer.metadata, L"psd.pixel_mask.default", std::to_wstring(mask->default_value));
    }
    if (source.vectorMask) AppendMetadata(layer.metadata, L"psd.vector_mask", L"1");
    if (source.metadata.vector_mask && source.metadata.vector_mask->valid) {
        AppendMetadata(layer.metadata, L"psd.vector_mask.linked",
                       source.metadata.vector_mask->linked_to_layer ? L"1" : L"0");
    }
    if (source.metadata.curves.valid) {
        AppendMetadata(layer.metadata, L"psd.curves", L"1");
    }
    if (source.kind == LayerKind::Group) {
        AppendMetadata(layer.metadata, L"psd.group.pass_through",
                       source.blendMode == "pass" ? L"1" : L"0");
    }
    if (source.layerEffects) AppendMetadata(layer.metadata, L"psd.layer_effects", L"1");
    if (source.imageReplaceSupported) AppendMetadata(layer.metadata, L"psd.image_replace_supported", L"1");
    if (source.protectionFlags != 0) AppendMetadata(layer.metadata, L"psd.protection_flags", std::to_wstring(source.protectionFlags));
    if (source.smartObjectEmbedded) AppendMetadata(layer.metadata, L"psd.smart_object.embedded", L"1");
    if (source.smartObjectExternal) AppendMetadata(layer.metadata, L"psd.smart_object.external", L"1");
    if (!source.smartObjectId.empty()) {
        AppendMetadata(layer.metadata, L"psd.smart_object.id", Utf8ToWide(source.smartObjectId));
    }
    if (!source.smartObjectFilename.empty()) {
        AppendMetadata(layer.metadata, L"psd.smart_object.filename", Utf8ToWide(source.smartObjectFilename));
    }
    if (!source.smartObjectFiletype.empty()) {
        AppendMetadata(layer.metadata, L"psd.smart_object.filetype", Utf8ToWide(source.smartObjectFiletype));
    }
    if (!source.unsupportedReason.empty()) {
        AppendMetadata(layer.metadata, L"psd.unsupported_reason", Utf8ToWide(source.unsupportedReason));
    }
    if (source.photoshopId)
        AppendMetadata(layer.metadata, L"psd.photoshop_id", std::to_wstring(*source.photoshopId));
    if (source.clippingBaseIndex)
        AppendMetadata(layer.metadata, L"psd.clipping_base", std::to_wstring(*source.clippingBaseIndex));
    if (source.hasAlpha) AppendMetadata(layer.metadata, L"psd.alpha", L"1");
    if (source.fillOpacity != 1.0f)
        AppendMetadata(layer.metadata, L"psd.fill_opacity", std::to_wstring(source.fillOpacity));
    if (source.metadata.has_transform) {
        std::wstring transform;
        for (const double v : source.metadata.transform) {
            if (!transform.empty()) transform += L",";
            transform += std::to_wstring(v);
        }
        AppendMetadata(layer.metadata, L"psd.transform", std::move(transform));
    }
    for (const MetadataEntry& entry : source.fallbackMetadata) {
        AppendMetadata(layer.metadata, Utf8ToWide(entry.key), Utf8ToWide(entry.value));
    }
    return layer;
}

std::vector<fasticc::QiewerLayer> BuildLayerTree(const DocumentSnapshot& snapshot, bool& malformed) {
    std::vector<fasticc::QiewerLayer> roots;
    std::vector<std::vector<fasticc::QiewerLayer>> children(snapshot.layers.size());
    for (std::size_t i = 0; i < snapshot.layers.size(); ++i) {
        const auto& source = snapshot.layers[i];
        malformed |= !source.relationshipsValid;
        if (source.section == LayerSection::GroupEnd) continue;
        auto layer = ConvertLayer(source);
        layer.children = std::move(children[i]);
        std::reverse(layer.children.begin(), layer.children.end());
        if (source.parentIndex && *source.parentIndex > i && *source.parentIndex < snapshot.layers.size() &&
            snapshot.layers[*source.parentIndex].kind == LayerKind::Group) {
            children[*source.parentIndex].push_back(std::move(layer));
        } else {
            malformed |= source.parentIndex.has_value();
            roots.push_back(std::move(layer));
        }
    }
    std::reverse(roots.begin(), roots.end());
    return roots;
}

}  // namespace

fasticc::QiewerDocument ToQiewerDocument(
    const DocumentSnapshot& snapshot,
    fasticc::DocumentId documentId) {
    bool malformed = false;
    auto roots = BuildLayerTree(snapshot, malformed);

    std::vector<fasticc::DocumentMetadataEntry> metadata;
    AppendMetadata(metadata, L"source.backend", L"CurrentBackend");
    AppendMetadata(metadata, L"source.format", snapshot.fileVersion == 2u ? L"PSB" : L"PSD");
    AppendMetadata(metadata, L"source.path", snapshot.sourcePath.wstring());
    AppendMetadata(metadata, L"psd.version", std::to_wstring(snapshot.fileVersion));
    AppendMetadata(metadata, L"psd.depth", std::to_wstring(snapshot.depth));
    AppendMetadata(metadata, L"psd.color_mode", std::to_wstring(snapshot.colorMode));
    AppendMetadata(metadata, L"psd.negative_layer_count", snapshot.negativeLayerCount ? L"1" : L"0");
    AppendMetadata(metadata, L"psd.supports_composite_refresh", snapshot.supportsCompositeRefresh ? L"1" : L"0");
    AppendMetadata(metadata, L"psd.save_authority", L"existing-current-path");
    AppendMetadata(metadata, L"psd.unsupported_preservation", L"existing-native-document");
    if (malformed) {
        AppendMetadata(metadata, L"psd.grouping_warning", L"unbalanced-section-markers");
    }

    fasticc::QiewerDocument document;
    document.BeginStructured(
        documentId,
        snapshot.width,
        snapshot.height,
        std::move(roots),
        std::move(metadata));
    return document;
}

}  // namespace qiewer::psdbackend
