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

void ApplyTextInfo(LayerRecord& out, const psdtext::TextLayerInfo& text) {
    out.kind = LayerKind::Text;
    out.blendMode = text.blend_mode;
    out.opacity = static_cast<float>(text.opacity) / 255.0f;
    out.clipping = text.clipping;
    out.protectionFlags = text.protection_flags;
    out.pixelMask = text.has_pixel_mask;
    out.vectorMask = text.has_vector_mask;
    out.layerEffects = text.has_layer_effects;
    if (text.protection_flags != 0) AddMetadata(out, "psd.protection_flags", std::to_string(text.protection_flags));
    AddMetadata(out, "psd.text.paragraph", BoolText(text.paragraph_text));
    AddMetadata(out, "psd.text.path", BoolText(text.path_text));
    AddMetadata(out, "psd.text.vertical", BoolText(text.vertical_text));
    AddMetadata(out, "psd.text.warped", BoolText(text.warped_text));
    AddMetadata(out, "psd.text.nontrivial_transform", BoolText(text.nontrivial_transform));
    AddMetadata(out, "psd.text.multiple_style_runs", BoolText(text.multiple_style_runs));
    AddMetadata(out, "psd.text.advanced_style", BoolText(text.advanced_text_style));
}

void ApplyImageInfo(LayerRecord& out, const psdtext::ImageLayerInfo& image) {
    out.kind = image.smart_object
        ? LayerKind::SmartObject
        : (image.adjustment_or_fill ? LayerKind::AdjustmentOrFill : LayerKind::Raster);
    out.bounds.top = image.top;
    out.bounds.left = image.left;
    out.bounds.bottom = image.bottom;
    out.bounds.right = image.right;
    out.bounds.valid = image.right > image.left && image.bottom > image.top;
    out.blendMode = image.blend_mode;
    out.opacity = static_cast<float>(image.opacity) / 255.0f;
    out.clipping = image.clipping;
    out.protectionFlags = image.protection_flags;
    out.pixelMask = image.has_pixel_mask;
    out.vectorMask = image.has_vector_mask;
    out.layerEffects = image.has_layer_effects;
    if (image.protection_flags != 0) AddMetadata(out, "psd.protection_flags", std::to_string(image.protection_flags));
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
    const psdtext::Document document = psdtext::Document::load(path);

    DocumentSnapshot snapshot;
    snapshot.sourcePath = path;
    snapshot.fileVersion = document.version();
    snapshot.depth = document.depth();
    snapshot.colorMode = document.colorMode();
    snapshot.width = document.width();
    snapshot.height = document.height();
    snapshot.capabilities = GetCapabilities();
    snapshot.layers.reserve(document.layerRecordCount());

    for (std::size_t i = 0; i < document.layerRecordCount(); ++i) {
        const psdtext::LayerRecordInfo record = document.layerRecordInfo(i);
        LayerRecord out;
        out.nameUtf8 = record.name_utf8;
        out.stackIndex = record.stack_index;
        out.visible = record.visible;
        out.section = NormalizeSection(record.section_type);
        out.kind = (out.section == LayerSection::GroupOpen || out.section == LayerSection::GroupClosed)
            ? LayerKind::Group : LayerKind::Unknown;
        out.imageReplaceSupported = record.image_replace_supported;
        out.protectionFlags = record.protection_flags;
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
        if (out.section == LayerSection::GroupOpen || out.section == LayerSection::GroupClosed) {
            out.kind = LayerKind::Group;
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

}  // namespace qiewer::psdbackend
