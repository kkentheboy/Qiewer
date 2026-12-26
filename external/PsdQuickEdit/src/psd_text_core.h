#pragma once

#include "../../../src/file_identity.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace psdtext {

struct TextLayerInfo {
    std::string name_utf8;
    std::string text_utf8;
    std::vector<std::string> font_postscript_names;

    // Read-only compatibility hints for the UI. These never alter the PSD;
    // they only explain which Photoshop features are present on the layer.
    bool paragraph_text = false;
    bool path_text = false;
    bool vertical_text = false;
    bool warped_text = false;
    bool nontrivial_transform = false;
    bool rotated_or_skewed = false;
    bool multiple_style_runs = false;
    bool multiple_paragraph_runs = false;
    bool advanced_text_style = false;
    bool has_layer_effects = false;
    std::vector<std::string> layer_effect_names;
    bool has_pixel_mask = false;
    bool has_vector_mask = false;
    bool has_extra_channels = false;
    bool multiple_fonts = false;
    std::size_t stack_index = 0; // raw PSD layer-record index; lower index = background, higher index = foreground
    bool visible = true;
    std::string blend_mode = "norm";
    uint8_t opacity = 255;
    uint8_t clipping = 0;
    uint32_t protection_flags = 0;
};


struct CurvesAdjustmentInfo {
    bool valid = false;
    std::array<bool, 4> has_lut = {false, false, false, false};
    // Channel 0 = master/composite, 1 = R, 2 = G, 3 = B.
    std::array<std::array<uint8_t, 256>, 4> lut{};
};

struct AlphaMaskRaster {
    int32_t top = 0;
    int32_t left = 0;
    int32_t bottom = 0;
    int32_t right = 0;
    uint8_t default_value = 255;
    std::vector<uint8_t> alpha;
    uint32_t sample_width = 0, sample_height = 0;
};

enum class LayerSectionType : uint8_t {
    Content = 0,
    GroupOpen = 1,
    GroupClosed = 2,
    GroupEnd = 3,
};

enum class LayerKind : uint8_t {
    Raster, Group, Text, SmartObject, Adjustment, Fill, Shape, Empty, Unknown
};

struct LayerBounds {
    int32_t top = 0, left = 0, bottom = 0, right = 0;
    bool valid() const noexcept { return bottom > top && right > left; }
    bool operator==(const LayerBounds& other) const noexcept {
        return top == other.top && left == other.left && bottom == other.bottom && right == other.right;
    }
};

struct LayerRasterRequest {
    LayerBounds area;
    uint32_t step = 1;
    bool operator==(const LayerRasterRequest& other) const noexcept {
        return area == other.area && step == other.step;
    }
};

// Mask coordinates are kept in their original coordinate system.  The flags
// and optional parameters remain available even when a mask is disabled.
struct LayerMaskInfo {
    LayerBounds bounds{};
    uint8_t default_value = 255;
    uint8_t flags = 0;
    bool relative_to_layer = false;
    bool disabled = false;
    bool inverted = false;
    bool from_vector = false;
    std::optional<uint8_t> density;
    std::optional<double> feather;
};

struct VectorMaskKnot {
    uint16_t selector = 0;
    std::array<double, 6> coordinates{}; // normalized y,x for preceding/anchor/leaving
};

struct VectorMaskPath {
    bool closed = false;
    std::vector<VectorMaskKnot> knots;
};

struct VectorMaskInfo {
    uint32_t version = 0, flags = 0;
    bool valid = false;
    bool disabled = false, inverted = false, linked_to_layer = true;
    bool initial_fill = false;
    std::optional<uint8_t> density;
    std::optional<double> feather;
    std::vector<VectorMaskPath> paths;
};

// The parser owns these bytes. Unrecognized blocks and their padding survive
// round trips through the same layer record serializer.
struct LayerAdditionalBlock {
    std::string signature, key;
    int length_bytes = 4;
    std::vector<uint8_t> data, padding;
};

enum class LayerOperation : uint8_t {
    Rename, ImportContent, MoveContainer, TransformContent, ReplaceSource,
    EditText, TextGeometryScale, MoveGroup, MoveLinked, Count
};

struct OperationCapability {
    bool canPreview = false, canCommitEdit = false;
    bool canSavePSD = false, canExportFlattened = false;
    std::string previewReason, commitReason, saveReason, exportReason;
};

struct LayerRecordInfo {
    std::string name_utf8;
    std::size_t stack_index = 0;
    bool visible = true;
    LayerSectionType section_type = LayerSectionType::Content;
    std::optional<std::size_t> text_index;
    std::optional<std::size_t> image_index;
    bool adjustment_or_fill = false;
    bool shape_layer = false;
    bool smart_object = false;
    bool image_replace_supported = false;
    uint32_t protection_flags = 0;
    uint8_t clipping = 0;
    // Read-only layer-tree projections. Full mask/effect rendering remains the
    // existing renderer's responsibility; these flags only drive presentation.
    bool has_pixel_mask = false;
    bool has_vector_mask = false;
    bool has_layer_effects = false;
    // A native ID is preserved separately. stable_id is unique within this
    // document, including records without a unique native ID.
    std::optional<uint32_t> photoshop_id;
    uint64_t stable_id = 0;
    LayerKind kind = LayerKind::Unknown;
    LayerBounds bounds{};
    std::optional<std::size_t> parent_index, clipping_base_index;
    bool relationships_valid = true;
    bool has_alpha = false;
    std::string blend_mode = "norm";
    uint8_t opacity = 255, fill_opacity = 255;
};

// The richer projection is requested only by consumers that need it.
struct LayerMetadata {
    std::optional<LayerMaskInfo> user_mask, real_mask;
    std::optional<VectorMaskInfo> vector_mask;
    CurvesAdjustmentInfo curves{};
    std::vector<std::string> effect_names;
    std::string smart_object_id, smart_object_filename, smart_object_filetype;
    bool smart_object_embedded = false, smart_object_external = false;
    bool has_smart_object_transform = false;
    std::array<double, 8> smart_object_transform{};
    uint32_t smart_object_source_width = 0, smart_object_source_height = 0;
    std::array<double, 6> transform = {1, 0, 0, 1, 0, 0};
    bool has_transform = false;
};

struct LayerColorOverlay {
    std::string blend_mode;
    std::array<float, 3> rgb{};
    float opacity = 0;
    bool operator==(const LayerColorOverlay& other) const noexcept {
        return blend_mode == other.blend_mode && rgb == other.rgb && opacity == other.opacity;
    }
};

struct ImageLayerInfo {
    std::string name_utf8;
    int32_t top = 0;
    int32_t left = 0;
    int32_t bottom = 0;
    int32_t right = 0;
    bool replace_supported = false;
    bool empty_layer = false;
    bool import_supported = false;
    bool smart_object = false;
    bool smart_object_embedded = false;
    bool smart_object_external = false;
    std::string smart_object_id;
    std::string smart_object_filename;
    std::string smart_object_filetype;
    bool has_smart_object_transform = false;
    std::array<double, 8> smart_object_transform = {0,0,0,0,0,0,0,0};
    uint32_t smart_object_source_width = 0;
    uint32_t smart_object_source_height = 0;
    std::size_t stack_index = 0; // raw PSD layer-record index; lower index = background, higher index = foreground
    bool visible = true;
    bool adjustment_or_fill = false;
    bool shape_layer = false;
    bool curves_adjustment = false;
    CurvesAdjustmentInfo curves;
    bool has_alpha = false;
    bool has_pixel_mask = false;
    bool has_vector_mask = false;
    bool has_layer_effects = false;
    std::vector<std::string> layer_effect_names;
    std::string blend_mode = "norm";
    uint8_t opacity = 255;
    uint8_t clipping = 0;
    uint32_t protection_flags = 0;
    std::string unsupported_reason;
};

struct ImageRaster {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba; // row-major RGBA8
};

struct PositionedImageRaster {
    int32_t top = 0;
    int32_t left = 0;
    int32_t bottom = 0;
    int32_t right = 0;
    ImageRaster raster;
};

struct PositionedFloatRaster {
    LayerBounds bounds;
    uint32_t width = 0, height = 0;
    std::vector<float> rgba; // Row-major premultiplied RGBA in the document space.
};

struct RgbRaster {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgb;   // row-major straight RGB8
    // Optional row-major alpha. Empty means opaque/unknown legacy composite.
    // Image replacement can populate this when a bottom Smart Object becomes
    // transparent after Replace Contents (e.g. Contain letterboxing).
    std::vector<uint8_t> alpha;
};

enum class TextCompositeFidelity { Native, Reconstructed, Provisional };

// Read-only source proxy for the verified ordinary two-layer text move path.
// The glyph bounds remain in native document coordinates when its pixels are reduced.
bool CompositeImportedTopLayer(RgbRaster& canvas, const ImageRaster& raster, const LayerBounds& bounds,
                               uint8_t opacity, double scaleX, double scaleY,
                               const std::function<bool()>& cancelled = {});

struct TextTranslationProxy {
    RgbRaster background;
    PositionedImageRaster glyph;
};

struct SaveReport {
    fasticc::FileIdentityRecord stagedIdentity{};
    bool thumbnail_refreshed = false;
    bool merged_composite_refreshed = false;
    std::string thumbnail_note;
};

using JpegEncoder = std::function<std::vector<uint8_t>(
    const std::vector<uint8_t>& rgb,
    uint32_t width,
    uint32_t height)>;

struct TextRenderSpec {
    std::string text_utf8;
    std::string font_postscript_name;
    std::string original_text_utf8;
    std::string original_font_postscript_name;
    double origin_x = 0.0;
    double origin_y = 0.0;
    double font_size = 12.0;
    double original_font_size = 12.0;
    double tracking = 0.0;          // Photoshop tracking, 1/1000 em
    double horizontal_scale = 1.0;
    double vertical_scale = 1.0;
    bool faux_bold = false;
    bool faux_italic = false;
    bool horizontal = true;

    // Photoshop paragraph/box text. EngineData /Shapes /ShapeType == 1
    // uses /BoxBounds as the layout frame. Point text leaves this false.
    bool paragraph_text = false;
    bool path_text = false;
    bool has_text_box = false;
    double text_box_left = 0.0;
    double text_box_top = 0.0;
    double text_box_right = 0.0;
    double text_box_bottom = 0.0;
    int justification = 0;          // 0 left, 1 right, 2 center, 3..6 justify
    bool auto_leading = true;
    double leading = 0.0;           // Photoshop text units; used when auto_leading=false

    // TySh affine transform. v21 still treats rotation/skew/warping as an
    // unsupported raster-refresh case rather than silently rendering it wrong.
    double transform_xx = 1.0;
    double transform_xy = 0.0;
    double transform_yx = 0.0;
    double transform_yy = 1.0;
    bool nontrivial_transform = false;
    bool rotated_or_skewed = false;
    bool warped_text = false;
    bool multiple_style_runs = false;
    bool multiple_paragraph_runs = false;
    bool underline = false;
    bool strikethrough = false;
    bool advanced_text_style = false;
    double fill_a = 1.0;
    double fill_r = 1.0;
    double fill_g = 1.0;
    double fill_b = 1.0;
    bool has_bounding_box = false;
    double bounding_left = 0.0;
    double bounding_top = 0.0;
    double bounding_right = 0.0;
    double bounding_bottom = 0.0;

    // Existing Photoshop-rendered alpha ink bounds in document pixels.
    // v21 uses these as the authoritative visual-size/placement reference
    // when refreshing edited text, instead of assuming Photoshop FontSize
    // maps 1:1 to DirectWrite DIPs.
    bool has_reference_raster_ink = false;
    double reference_ink_left = 0.0;
    double reference_ink_top = 0.0;
    double reference_ink_right = 0.0;
    double reference_ink_bottom = 0.0;

    // Optional user geometric transform applied cleanly on top of calibrated TySh axes.
    bool has_geometry_transform = false;
    double user_scale_x = 1.0;
    double user_scale_y = 1.0;
    double user_rotation_degrees = 0.0;
};

struct RasterizedText {
    int32_t top = 0;
    int32_t left = 0;
    int32_t bottom = 0;
    int32_t right = 0;
    // Ink bounds in the TySh local coordinate system, excluding the PSD
    // layer-record antialias padding around the raster.
    double local_ink_left = 0.0;
    double local_ink_top = 0.0;
    double local_ink_right = 0.0;
    double local_ink_bottom = 0.0;
    uint8_t red = 255;
    uint8_t green = 255;
    uint8_t blue = 255;
    uint32_t line_count = 1;
    std::vector<uint8_t> alpha;     // row-major, (right-left)*(bottom-top)
};

class Document {
public:
    Document() = default;

    static Document load(const std::filesystem::path& path);

    std::size_t textLayerCount() const noexcept;
    const TextLayerInfo& textLayer(std::size_t index) const;
    std::size_t imageLayerCount() const noexcept;
    const ImageLayerInfo& imageLayer(std::size_t index) const;
    std::size_t layerRecordCount() const noexcept;
    LayerRecordInfo layerRecordInfo(std::size_t index) const;
    const std::vector<LayerAdditionalBlock>& layerAdditionalBlocks(std::size_t index) const;
    LayerMetadata layerMetadata(std::size_t index) const;
    // Empty overlay with supported=true means all legacy effects are disabled.
    std::optional<LayerColorOverlay> previewColorOverlay(std::size_t index, bool& supported) const;
    bool previewLayerHasDefaultBlending(std::size_t index) const;
    OperationCapability operationCapability(std::size_t recordIndex, LayerOperation operation,
        const std::vector<std::size_t>& affected = {}, bool importedContent = false) const;
    OperationCapability textSaveCapability(std::size_t recordIndex, bool fontAvailable,
        const std::string& missingFontName = {}) const;
    bool hasComplexLayerEffects(std::size_t recordIndex) const;
    void setLayerPixelMaskBounds(std::size_t recordIndex,
        int32_t docTop, int32_t docLeft, int32_t docBottom, int32_t docRight);
    void setLayerVisible(std::size_t recordIndex, bool visible);
    std::vector<std::size_t> operationTargets(std::size_t recordIndex, LayerOperation operation) const;
    // A gesture captures the same target set at Begin and checks it again at Update.
    bool operationCovers(std::size_t recordIndex, LayerOperation operation,
        const std::vector<std::size_t>& affected, const std::vector<std::size_t>& requested,
        std::string& reason, bool stagedContent = false) const;
    std::optional<ImageRaster> imageLayerRawRaster(std::size_t index) const;
    std::optional<PositionedFloatRaster> previewLayerRaster16(std::size_t recordIndex,
        const LayerRasterRequest* request, std::size_t maxPixels) const;
    std::optional<ImageRaster> previewEmbeddedSmartObjectRaster(std::size_t index,
        std::size_t maxPixels) const;
    std::optional<PositionedImageRaster> previewImageLayerRaster(std::size_t index,
        const LayerRasterRequest& request, std::size_t maxPixels) const;
    std::optional<ImageRaster> imageLayerRaster(std::size_t index) const;
    std::optional<AlphaMaskRaster> imageLayerMask(std::size_t index) const;
    std::optional<AlphaMaskRaster> previewLayerMask(
        std::size_t recordIndex, std::size_t maxPixels, bool& supported,
        const LayerRasterRequest* request = nullptr) const;
    std::optional<PositionedImageRaster> textLayerRaster(std::size_t index, bool originalOnly = false) const;

    // Integer document-pixel translation of existing glyph channels (no font rasterization).
    std::optional<std::array<int32_t, 4>> textLayerBounds(std::size_t index) const;
    bool supportsTextTranslation(std::size_t index) const;
    // Worker-only bounded proxy. No proxy is returned without native composite proof.
    std::optional<TextTranslationProxy> prepareTextTranslationProxy(
        std::size_t index, uint32_t maxEdge, std::string& note) const;
    void setTextTranslation(std::size_t index, int32_t dx, int32_t dy);
    void setText(std::size_t index, const std::string& utf8);
    void setFont(std::size_t index, const std::string& postscriptName);
    void setFontSize(std::size_t index, double size);
    void setTextColor(std::size_t index, double r, double g, double b);
    void setTextJustification(std::size_t index, int justification);
    void setTextBoxBounds(std::size_t index, double left, double top, double right, double bottom);
    // Apply geometric scale and clockwise rotation (degrees) around the layer
    // visual center. Serialized natively into TySh xx/xy/yx/yy/tx/ty on save.
    void setTextTransform(std::size_t index, double scaleX, double scaleY, double rotationDegrees,
                          double anchorShiftX = 0.0, double anchorShiftY = 0.0);
    std::optional<std::array<double, 6>> textTransformMatrix(std::size_t index) const;
    void setLayerName(std::size_t index, const std::string& utf8);
    void setImageLayerName(std::size_t index, const std::string& utf8);
    void setImageLayerBounds(std::size_t index, int32_t top, int32_t left, int32_t bottom, int32_t right);
    void setImageRaster(std::size_t index, const ImageRaster& raster);

    // True embedded Smart Object replacement. The linked payload is replaced
    // while the original placed-layer transform is preserved. The caller
    // supplies a source canvas with the same dimensions as the original Smart
    // Object source, which mirrors Photoshop Replace Contents semantics without
    // rewriting the placement transform.
    void replaceEmbeddedSmartObject(
        std::size_t index,
        const std::vector<uint8_t>& sourceBytes,
        const std::string& filenameUtf8,
        const std::string& fileTypeFourCC,
        uint32_t sourceWidth,
        uint32_t sourceHeight);
    // Returns true for single-instance, axis-aligned, non-warped embedded Smart Objects
    // whose SoLd/PlLd 8-point Trnf quad can be safely rewritten to match new bounds.
    bool canRewriteSmartObjectBounds(std::size_t index, std::string* reason = nullptr) const;
    void setSmartObjectBoundsTransform(
        std::size_t index, int32_t top, int32_t left, int32_t bottom, int32_t right);

    TextRenderSpec renderSpec(std::size_t index) const;
    void setRasterizedText(std::size_t index, RasterizedText raster);

    // Decode Photoshop's saved merged composite for the Image-tab canvas.
    // maxEdge==0 keeps the original document dimensions.
    std::optional<RgbRaster> mergedCompositePreview(
        uint32_t maxEdge, std::string& note) const;

    // Reconstruct changed regions from the native layer stack when verified
    // against the saved merge. A provisional result is for display only.
    // maxEdge==0 keeps full document resolution.
    std::optional<RgbRaster> editedTextCompositePreview(
        uint32_t maxEdge, std::string& note, TextCompositeFidelity* fidelity = nullptr,
        const std::function<bool()>& canceled = {}) const;

    // Save-time text-domain verification. Recompute the complete text-edited
    // composite from the document state and require the caller's raster to
    // match it exactly. Image geometry/replacement is composed separately by
    // the existing UI compositor, so this check is intentionally called before
    // those image edits are applied to the serialization copy.
    void validateTextCompositeForSave(const RgbRaster& refreshedComposite, std::string& note) const;

    SaveReport saveAs(
        const std::filesystem::path& path,
        const JpegEncoder& jpegEncoder = {},
        bool createNew = false,
        const RgbRaster* refreshedComposite = nullptr,
        const RgbRaster* prevalidatedTextComposite = nullptr,
        bool unifiedCompositorVerified = false);

    // QuickEdit only writes composites whose RGB planes can be replaced
    // without changing the meaning of merged transparency or auxiliary channels.
    bool supportsCompositeRefresh() const noexcept;
    bool hasNegativeLayerCount() const noexcept { return negative_layer_count_; }

    uint16_t version() const noexcept { return version_; }
    uint16_t depth() const noexcept { return depth_; }
    uint16_t colorMode() const noexcept { return color_mode_; }
    uint32_t width() const noexcept { return width_; }
    uint32_t height() const noexcept { return height_; }
    const std::vector<uint8_t>& imageResourcePrefix() const noexcept {
        return file_prefix_before_layer_mask_length_;
    }

private:
    using AdditionalBlock = LayerAdditionalBlock;

    struct LayerRecord {
        std::vector<uint8_t> fixed_prefix;
        std::vector<uint8_t> extra_prefix;
        std::vector<AdditionalBlock> blocks;
        std::vector<uint8_t> extra_tail;
        std::vector<int16_t> channel_ids;
        std::vector<uint64_t> channel_lengths;
        std::vector<std::vector<uint8_t>> channel_data;
        std::string pascal_name;
        std::string unicode_name_utf8;
        std::size_t pascal_prefix_size = 0;
        std::string blend_mode = "norm";
        uint8_t opacity = 255;
        uint8_t clipping = 0;
        uint8_t flags = 0;
        bool visibility_changed = false;
        uint32_t protection_flags = 0;
        std::optional<uint32_t> photoshop_id;
        uint64_t stable_id = 0;
        std::optional<std::size_t> parent_index, clipping_base_index;
        std::vector<std::size_t> clipping_children;
        bool relationships_valid = true;
        std::optional<std::size_t> text_block_index;
        std::optional<std::size_t> public_text_index;
        std::optional<std::size_t> public_image_index;
    };
    std::optional<AlphaMaskRaster> decodeLayerMask(const LayerRecord& layer,
        int32_t layerLeft, int32_t layerTop, std::size_t maxPixels, bool* supported,
        const LayerRasterRequest* request = nullptr) const;

    struct TextRasterSnapshot {
        int32_t top = 0;
        int32_t left = 0;
        int32_t bottom = 0;
        int32_t right = 0;
        std::vector<uint8_t> alpha;
        std::vector<uint8_t> red;
        std::vector<uint8_t> green;
        std::vector<uint8_t> blue;
    };

    struct TextEditState {
        std::size_t layer_record_index = 0;
        TextLayerInfo info;
        std::optional<std::string> new_text_utf8;
        std::optional<std::string> new_font_postscript;
        std::optional<double> new_font_size;
        std::optional<std::array<double, 3>> new_fill_rgb;
        std::optional<int> new_justification;
        std::optional<std::array<double, 4>> new_text_box;
        std::optional<std::string> new_name_utf8;
        std::optional<int32_t> txt2_text_index;
        std::optional<TextRasterSnapshot> original_raster;
        std::optional<RasterizedText> rasterized;
        std::array<int32_t, 2> translation = {0, 0};
        bool has_geometry_transform = false;
        double user_scale_x = 1.0;
        double user_scale_y = 1.0;
        double user_rotation_degrees = 0.0;
        double anchor_shift_x = 0.0;
        double anchor_shift_y = 0.0;
    };


    struct ImageEditState {
        std::size_t layer_record_index = 0;
        ImageLayerInfo info;
        std::optional<std::string> new_name_utf8;
        bool raster_replaced = false;
        // Geometry edits are a distinct visual edit from raster replacement.
        // Multi-edit composite proofs must not mistake the unchanged pixels of
        // the old layer frame for an unedited document.
        bool bounds_replaced = false;
        bool mask_bounds_replaced = false;
    };

    uint16_t version_ = 0;
    uint16_t channels_ = 0;
    uint16_t depth_ = 0;
    uint16_t color_mode_ = 0;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    bool negative_layer_count_ = false;

    std::vector<uint8_t> file_prefix_before_layer_mask_length_;
    std::vector<uint8_t> file_suffix_after_layer_mask_;
    std::vector<uint8_t> global_layer_mask_bytes_;
    std::vector<AdditionalBlock> document_blocks_;
    std::optional<std::size_t> layer_info_block_index_;
    std::vector<uint8_t> primary_layer_info_;
    std::vector<uint8_t> document_extra_tail_;
    std::vector<LayerRecord> layers_;
    std::vector<TextEditState> text_layers_;
    std::vector<ImageEditState> image_layers_;

    struct ThumbnailRgb {
        uint32_t width = 0;
        uint32_t height = 0;
        std::vector<uint8_t> rgb;
    };

    static Document parseSerialized(const std::vector<uint8_t>& bytes);
    void buildLayerRelationships();
    std::optional<ImageRaster> decodeImageLayer(std::size_t index, bool applyMask) const;
    std::vector<uint8_t> buildFile();
    std::optional<TextTranslationProxy> verifiedTextTranslationSource(
        std::size_t index, std::string& note) const;
    std::vector<uint8_t> encodeRefreshedComposite(const RgbRaster& raster) const;
    std::optional<RgbRaster> translatedTextComposite(std::size_t index, uint32_t maxEdge, std::string& note) const;
    std::optional<ThumbnailRgb> renderSimpleThumbnail(
        uint32_t maxEdge,
        std::string& note) const;
};

} // namespace psdtext
