#pragma once

#include "psd_text_core.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace qiewer::psdbackend {

struct Capabilities {
    bool psd = false;
    bool psb = false;
    bool layerTree = false;
    bool pixelMaskReference = false;
    bool vectorMaskReference = false;
    bool textPlaceholder = false;
    bool smartObjectReference = false;
    bool lazyLayerPixels = false;
    bool currentRoundTripSave = false;
};

enum class LayerSection : std::uint8_t {
    Content = 0,
    GroupOpen = 1,
    GroupClosed = 2,
    GroupEnd = 3,
};

enum class LayerKind : std::uint8_t {
    Raster = 0,
    Group = 1,
    Text = 2,
    SmartObject = 3,
    AdjustmentOrFill = 4,
    Unknown = 5,
    Shape,
    Empty,
};

struct MetadataEntry {
    std::string key;
    std::string value;
};

struct LayerBounds {
    std::int32_t top = 0;
    std::int32_t left = 0;
    std::int32_t bottom = 0;
    std::int32_t right = 0;
    bool valid = false;
};

struct LayerRecord {
    std::string nameUtf8;
    std::size_t stackIndex = 0;
    std::uint64_t stableId = 0;
    std::optional<std::uint32_t> photoshopId;
    std::optional<std::size_t> parentIndex, clippingBaseIndex;
    bool relationshipsValid = true;
    bool hasAlpha = false;
    bool visible = true;
    LayerSection section = LayerSection::Content;
    LayerKind kind = LayerKind::Unknown;
    LayerBounds bounds{};
    std::string blendMode = "norm";
    float opacity = 1.0f;
    float fillOpacity = 1.0f;
    std::uint8_t clipping = 0;
    std::uint32_t protectionFlags = 0;
    bool pixelMask = false;
    bool vectorMask = false;
    bool layerEffects = false;
    bool smartObjectEmbedded = false;
    bool smartObjectExternal = false;
    bool imageReplaceSupported = false;
    std::string smartObjectId;
    std::string smartObjectFilename;
    std::string smartObjectFiletype;
    std::string unsupportedReason;
    std::vector<MetadataEntry> fallbackMetadata;
    psdtext::LayerMetadata metadata;
};

struct DocumentSnapshot {
    std::filesystem::path sourcePath;
    std::uint16_t fileVersion = 0;
    std::uint16_t depth = 0;
    std::uint16_t colorMode = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool negativeLayerCount = false;
    bool supportsCompositeRefresh = false;
    Capabilities capabilities{};
    std::vector<LayerRecord> layers;

    psdtext::OperationCapability LayerOperationCapability(std::size_t index, psdtext::LayerOperation operation) const;
    psdtext::OperationCapability TextSaveCapability(
        std::size_t index, bool fontAvailable, const std::string& missingFontName = {}) const;
    std::optional<psdtext::ImageRaster> OriginalLayerPixels(std::size_t index) const;
    const std::vector<psdtext::LayerAdditionalBlock>& AdditionalBlocks(std::size_t index) const;

private:
    friend class CurrentBackend;
    std::shared_ptr<const psdtext::Document> native_;
};

class IPsdBackend {
public:
    virtual ~IPsdBackend() = default;
    virtual const char* Name() const noexcept = 0;
    virtual Capabilities GetCapabilities() const noexcept = 0;
    virtual DocumentSnapshot OpenStructure(const std::filesystem::path& path) const = 0;
};

// Adapter around the existing PsdQuickEdit parser/model. It deliberately exposes
// only normalized read-only structure in this PR. Existing UI/edit/save ownership
// remains on psdtext::Document and is not redirected through this interface yet.
class CurrentBackend final : public IPsdBackend {
public:
    const char* Name() const noexcept override;
    Capabilities GetCapabilities() const noexcept override;
    DocumentSnapshot OpenStructure(const std::filesystem::path& path) const override;
};

}  // namespace qiewer::psdbackend
