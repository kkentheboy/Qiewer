#include "psd_backend.h"

#include "psd_text_core.h"

#include <iomanip>
#include <sstream>
#include <string>

namespace qiewer::psdbackend {
namespace {

LayerSection NormalizeSection(psdtext::LayerSectionType section) noexcept {
    switch (section) {
    case psdtext::LayerSectionType::GroupOpen: return LayerSection::GroupOpen;
    case psdtext::LayerSectionType::GroupClosed: return LayerSection::GroupClosed;
    case psdtext::LayerSectionType::GroupEnd: return LayerSection::GroupEnd;
    case psdtext::LayerSectionType::Content:
    default: return LayerSection::Content;
    }
}

void AddMetadata(LayerRecord& out, std::string key, std::string value) {
    out.fallbackMetadata.push_back(MetadataEntry{std::move(key), std::move(value)});
}

std::string BoolText(bool value) {
    return value ? "1" : "0";
}

std::string SmartTransformText(const psdtext::ImageLayerInfo& image) {
    std::ostringstream stream;
    stream << std::setprecision(17);
    for (std::size_t i = 0; i < image.smart_object_transform.size(); ++i) {
        if (i != 0u) stream << ',';
        stream << image.smart_object_transform[i];
    }
    return stream.str();
}

LayerKind NormalizeKind(psdtext::LayerKind kind) noexcept {
    switch (kind) {
    case psdtext::LayerKind::Raster: return LayerKind::Raster;
    case psdtext::LayerKind::Group: return LayerKind::Group;
    case psdtext::LayerKind::Text: return LayerKind::Text;
    case psdtext::LayerKind::SmartObject: return LayerKind::SmartObject;
    case psdtext::LayerKind::Adjustment:
    case psdtext::LayerKind::Fill: return LayerKind::AdjustmentOrFill;
    case psdtext::LayerKind::Shape: return LayerKind::Shape;
    case psdtext::LayerKind::Empty: return LayerKind::Empty;
    default: return LayerKind::Unknown;
    }
}

void ApplyTextInfo(LayerRecord& out, const psdtext::TextLayerInfo& text) {
    AddMetadata(out, "psd.text.paragraph", BoolText(text.paragraph_text));
    AddMetadata(out, "psd.text.path", BoolText(text.path_text));
    AddMetadata(out, "psd.text.vertical", BoolText(text.vertical_text));
    AddMetadata(out, "psd.text.warped", BoolText(text.warped_text));
    AddMetadata(out, "psd.text.nontrivial_transform", BoolText(text.nontrivial_transform));
    AddMetadata(out, "psd.text.multiple_style_runs", BoolText(text.multiple_style_runs));
    AddMetadata(out, "psd.text.advanced_style", BoolText(text.advanced_text_style));
}

void ApplyImageInfo(LayerRecord& out, const psdtext::ImageLayerInfo& image) {
    out.smartObjectEmbedded = image.smart_object_embedded;
    out.smartObjectExternal = image.smart_object_external;
    out.imageReplaceSupported = image.replace_supported;
    out.smartObjectId = image.smart_object_id;
    out.smartObjectFilename = image.smart_object_filename;
    out.smartObjectFiletype = image.smart_object_filetype;
    out.unsupportedReason = image.unsupported_reason;
    if (image.has_smart_object_transform) {
        AddMetadata(out, "psd.smart_object.transform", SmartTransformText(image));
        AddMetadata(out, "psd.smart_object.source_width", std::to_string(image.smart_object_source_width));
        AddMetadata(out, "psd.smart_object.source_height", std::to_string(image.smart_object_source_height));
    }
    if (!image.unsupported_reason.empty()) {
        AddMetadata(out, "psd.unsupported_reason", image.unsupported_reason);
    }
}

}  // namespace

const char* CurrentBackend::Name() const noexcept {
    return "CurrentBackend";
}

Capabilities CurrentBackend::GetCapabilities() const noexcept {
    Capabilities capabilities;
    capabilities.psd = true;
    capabilities.psb = true;
    capabilities.layerTree = true;
    capabilities.pixelMaskReference = true;
    capabilities.vectorMaskReference = true;
    capabilities.textPlaceholder = true;
    capabilities.smartObjectReference = true;
    capabilities.lazyLayerPixels = true;
    capabilities.currentRoundTripSave = true;
    return capabilities;
}

DocumentSnapshot CurrentBackend::OpenStructure(const std::filesystem::path& path) const {
    DocumentSnapshot snapshot;
    snapshot.native_ = std::make_shared<const psdtext::Document>(psdtext::Document::load(path));
    const auto& document = *snapshot.native_;
    snapshot.sourcePath = path;
    snapshot.fileVersion = document.version();
    snapshot.depth = document.depth();
    snapshot.colorMode = document.colorMode();
    snapshot.width = document.width();
    snapshot.height = document.height();
    snapshot.negativeLayerCount = document.hasNegativeLayerCount();
    snapshot.supportsCompositeRefresh = document.supportsCompositeRefresh();
    snapshot.capabilities = GetCapabilities();
    snapshot.layers.reserve(document.layerRecordCount());

    for (std::size_t i = 0; i < document.layerRecordCount(); ++i) {
        const psdtext::LayerRecordInfo record = document.layerRecordInfo(i);
        LayerRecord out;
        out.nameUtf8 = record.name_utf8;
        out.stackIndex = record.stack_index;
        out.visible = record.visible;
        out.section = NormalizeSection(record.section_type);
        out.kind = NormalizeKind(record.kind);
        out.stableId = record.stable_id;
        out.photoshopId = record.photoshop_id;
        out.parentIndex = record.parent_index;
        out.clippingBaseIndex = record.clipping_base_index;
        out.relationshipsValid = record.relationships_valid;
        out.hasAlpha = record.has_alpha;
        out.bounds = {record.bounds.top, record.bounds.left, record.bounds.bottom, record.bounds.right,
                      record.bounds.valid()};
        out.blendMode = record.blend_mode;
        out.opacity = static_cast<float>(record.opacity) / 255.0f;
        out.fillOpacity = static_cast<float>(record.fill_opacity) / 255.0f;
        out.protectionFlags = record.protection_flags;
        out.clipping = record.clipping;
        out.pixelMask = record.has_pixel_mask;
        out.vectorMask = record.has_vector_mask;
        out.layerEffects = record.has_layer_effects;
        out.imageReplaceSupported = record.image_replace_supported;
        out.metadata = document.layerMetadata(i);
        AddMetadata(out, "psd.stack_index", std::to_string(record.stack_index));
        if (record.protection_flags != 0) AddMetadata(out, "psd.protection_flags", std::to_string(record.protection_flags));

        if (record.text_index && *record.text_index < document.textLayerCount()) {
            AddMetadata(out, "psd.text_index", std::to_string(*record.text_index));
            ApplyTextInfo(out, document.textLayer(*record.text_index));
        }
        if (record.image_index && *record.image_index < document.imageLayerCount()) {
            AddMetadata(out, "psd.image_index", std::to_string(*record.image_index));
            ApplyImageInfo(out, document.imageLayer(*record.image_index));
        }
        if (out.section == LayerSection::GroupEnd) {
            AddMetadata(out, "psd.group_end", "1");
        }
        if (record.adjustment_or_fill) {
            AddMetadata(out, "psd.adjustment_or_fill", "1");
        }
        if (record.smart_object) {
            AddMetadata(out, "psd.smart_object", "1");
        }
        if (out.pixelMask) AddMetadata(out, "psd.pixel_mask", "1");
        if (out.vectorMask) AddMetadata(out, "psd.vector_mask", "1");
        if (out.layerEffects) AddMetadata(out, "psd.layer_effects", "1");
        AddMetadata(out, "psd.clipping", std::to_string(out.clipping));
        AddMetadata(out, "psd.blend_mode", out.blendMode);
        snapshot.layers.push_back(std::move(out));
    }

    return snapshot;
}

psdtext::OperationCapability DocumentSnapshot::LayerOperationCapability(
    std::size_t index, psdtext::LayerOperation operation) const {
    if (native_) return native_->operationCapability(index, operation);
    psdtext::OperationCapability capability;
    capability.previewReason = capability.commitReason = capability.saveReason =
        capability.exportReason = "No native PSD layer data is available.";
    return capability;
}

psdtext::OperationCapability DocumentSnapshot::TextSaveCapability(
    std::size_t index, bool fontAvailable, const std::string& missingFontName) const {
    if (native_) return native_->textSaveCapability(index, fontAvailable, missingFontName);
    psdtext::OperationCapability capability;
    capability.previewReason = capability.commitReason = capability.saveReason =
        capability.exportReason = "No native PSD layer data is available.";
    return capability;
}

std::optional<psdtext::ImageRaster> DocumentSnapshot::OriginalLayerPixels(std::size_t index) const {
    if (!native_ || index >= native_->layerRecordCount() || native_->colorMode() != 3 ||
        (native_->depth() != 8 && native_->depth() != 16)) return std::nullopt;
    const auto record = native_->layerRecordInfo(index);
    if (record.image_index) return native_->imageLayerRawRaster(*record.image_index);
    if (record.text_index) {
        if (auto raster = native_->textLayerRaster(*record.text_index)) return std::move(raster->raster);
    }
    return std::nullopt;
}

const std::vector<psdtext::LayerAdditionalBlock>& DocumentSnapshot::AdditionalBlocks(std::size_t index) const {
    static const std::vector<psdtext::LayerAdditionalBlock> empty;
    return native_ && index < native_->layerRecordCount() ? native_->layerAdditionalBlocks(index) : empty;
}

}  // namespace qiewer::psdbackend
