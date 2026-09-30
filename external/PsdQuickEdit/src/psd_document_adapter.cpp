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
    case LayerKind::SmartObject: return fasticc::DocumentObjectKind::PlacedImage;
    case LayerKind::Raster:
    case LayerKind::AdjustmentOrFill:
    case LayerKind::Unknown:
    default: return fasticc::DocumentObjectKind::Raster;
    }
}

fasticc::QiewerLayer ConvertLayer(const LayerRecord& source) {
    fasticc::QiewerLayer layer;
    layer.id = fasticc::ObjectId{static_cast<std::uint64_t>(source.stackIndex) + 1u};
    layer.kind = MapKind(source);
    layer.name = Utf8ToWide(source.nameUtf8);
    layer.visible = source.visible;
    layer.blendMode = MapBlendMode(source.blendMode);
    layer.opacity = source.opacity;

    if (source.kind != LayerKind::Group) {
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
    if (source.vectorMask) AppendMetadata(layer.metadata, L"psd.vector_mask", L"1");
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
    for (const MetadataEntry& entry : source.fallbackMetadata) {
        AppendMetadata(layer.metadata, Utf8ToWide(entry.key), Utf8ToWide(entry.value));
    }
    return layer;
}

class TreeBuilder {
public:
    explicit TreeBuilder(const DocumentSnapshot& snapshot)
        : snapshot_(snapshot), index_(static_cast<std::ptrdiff_t>(snapshot.layers.size()) - 1) {}

    std::vector<fasticc::QiewerLayer> Build() {
        return BuildLevel(false);
    }

    bool MalformedGrouping() const noexcept { return malformedGrouping_; }

private:
    std::vector<fasticc::QiewerLayer> BuildLevel(bool nested) {
        std::vector<fasticc::QiewerLayer> result;
        while (index_ >= 0) {
            const LayerRecord& source = snapshot_.layers[static_cast<std::size_t>(index_)];
            if (source.section == LayerSection::GroupEnd) {
                --index_;
                if (nested) return result;
                malformedGrouping_ = true;
                continue;
            }

            if (source.section == LayerSection::GroupOpen || source.section == LayerSection::GroupClosed) {
                fasticc::QiewerLayer group = ConvertLayer(source);
                group.kind = fasticc::DocumentObjectKind::Group;
                --index_;
                group.children = BuildLevel(true);
                result.push_back(std::move(group));
                continue;
            }

            result.push_back(ConvertLayer(source));
            --index_;
        }
        if (nested) malformedGrouping_ = true;
        return result;
    }

    const DocumentSnapshot& snapshot_;
    std::ptrdiff_t index_ = -1;
    bool malformedGrouping_ = false;
};

}  // namespace

fasticc::QiewerDocument ToQiewerDocument(
    const DocumentSnapshot& snapshot,
    fasticc::DocumentId documentId) {
    TreeBuilder builder(snapshot);
    std::vector<fasticc::QiewerLayer> roots = builder.Build();

    std::vector<fasticc::DocumentMetadataEntry> metadata;
    AppendMetadata(metadata, L"source.backend", L"CurrentBackend");
    AppendMetadata(metadata, L"source.format", snapshot.fileVersion == 2u ? L"PSB" : L"PSD");
    AppendMetadata(metadata, L"source.path", snapshot.sourcePath.wstring());
    AppendMetadata(metadata, L"psd.version", std::to_wstring(snapshot.fileVersion));
    AppendMetadata(metadata, L"psd.depth", std::to_wstring(snapshot.depth));
    AppendMetadata(metadata, L"psd.color_mode", std::to_wstring(snapshot.colorMode));
    AppendMetadata(metadata, L"psd.save_authority", L"existing-current-path");
    AppendMetadata(metadata, L"psd.unsupported_preservation", L"existing-native-document");
    if (builder.MalformedGrouping()) {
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
