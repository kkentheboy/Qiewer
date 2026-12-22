#pragma once

#include "psd_text_core.h"

#include <d2d1_1.h>

#include <memory>
#include <optional>
#include <span>

namespace qiewer::psdedit {

enum class ViewportBlend : uint32_t { Normal, Multiply, Screen, Overlay };

struct ViewportPixels {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> bgra;
    std::vector<float> rgbaFloat;
};
ViewportPixels PremultiplyViewportPixels(psdtext::ImageRaster raster);

// Document-space placement. The clip keeps content transforms inside the
// original layer container while the same pixel texture is reused.
struct ViewportRect {
    float left = 0, top = 0, right = 0, bottom = 0;
    bool operator==(const ViewportRect&) const noexcept = default;
};
struct ViewportPlacement {
    ViewportRect destination;
    std::optional<ViewportRect> clip;
    float rotationDegrees = 0.0f;
    bool operator==(const ViewportPlacement&) const noexcept = default;
};

// The worker supplies immutable pixel resources. The canvas supplies physical
// pixel geometry at draw time, so a pan or zoom does not invalidate pixels.
struct ViewportLayer {
    enum class Kind { Pixels, Curves, IsolatedGroup, PassThroughGroup };
    Kind kind = Kind::Pixels;
    size_t recordIndex = 0;
    ViewportBlend blend = ViewportBlend::Normal;
    float opacity = 1.0f, fillOpacity = 1.0f;
    bool clipped = false;
    bool textGamma = false;
    bool isText = false;
    psdtext::LayerBounds bounds;
    std::optional<ViewportPlacement> placement;
    std::shared_ptr<const ViewportPixels> pixels;
    std::shared_ptr<const psdtext::AlphaMaskRaster> mask;
    bool maskLinked = false;
    std::optional<ViewportRect> maskBounds;
    std::shared_ptr<const psdtext::AlphaMaskRaster> vectorMask;
    bool vectorMaskLinked = true;
    std::optional<ViewportRect> vectorMaskBounds;
    std::shared_ptr<const psdtext::CurvesAdjustmentInfo> curves;
    std::optional<psdtext::LayerColorOverlay> overlay;
    std::vector<ViewportLayer> children;
};

struct ViewportLayerOverride {
    size_t recordIndex = 0;
    std::shared_ptr<const ViewportPixels> pixels;
    std::optional<psdtext::LayerBounds> bounds;
    std::optional<ViewportPlacement> placement;
    std::optional<ViewportRect> maskBounds;
    std::optional<ViewportRect> vectorMaskBounds;
    std::optional<bool> visible;
    bool forceVisibleEmpty = false;
};

struct ViewportLayerUpdate {
    size_t recordIndex = 0;
    int64_t dx = 0, dy = 0;
    std::optional<ViewportPlacement> placement;
    std::optional<ViewportRect> maskBounds;
    std::optional<ViewportRect> vectorMaskBounds;
    bool moveUnlinkedMask = false;
};

struct ViewportHitTestOptions {
    uint8_t alphaThreshold = 10;
    std::optional<size_t> selectedTextRecordIndex;
    std::span<const size_t> skipRecordIndices{};
    bool* outHitTextBoxGap = nullptr;
};

struct ViewportScene {
    uint32_t width = 0, height = 0;
    uint16_t sourceDepth = 8;
    std::optional<psdtext::LayerRasterRequest> sampling;
    std::vector<uint8_t> embeddedIcc;
    std::vector<ViewportLayer> layers; // bottom to top
};

struct ViewportTranslation {
    size_t recordIndex = 0;
    int64_t x = 0, y = 0;
};

psdtext::LayerRasterRequest SelectLayerRasterRequest(uint32_t width, uint32_t height,
    D2D1_RECT_F document, D2D1_RECT_F viewport);
std::shared_ptr<const ViewportScene> TransformViewportLayers(
    const std::shared_ptr<const ViewportScene>& scene,
    std::span<const ViewportLayerUpdate> updates);
std::shared_ptr<const ViewportScene> TranslateViewportLayer(
    const std::shared_ptr<const ViewportScene>& scene, size_t recordIndex, int64_t x, int64_t y);
std::shared_ptr<const ViewportScene> PlaceViewportLayer(
    const std::shared_ptr<const ViewportScene>& scene, size_t recordIndex, const ViewportPlacement& placement);
std::optional<size_t> HitTestViewportScene(
    const ViewportScene& scene,
    double docX,
    double docY,
    const ViewportHitTestOptions& options = {});
std::optional<psdtext::RgbRaster> RenderViewportSceneFullResolution(
    const std::shared_ptr<const ViewportScene>& scene,
    std::string& note,
    bool applyDisplayIcc = false,
    bool flattenOpaqueWhite = true,
    const std::function<bool()>& canceled = {});

// Worker-local source cache. Its keys are scoped to the immutable native
// document instance. Edited text resources are provided by its rasterizer.
class ViewportResources {
public:
    using TextRaster = std::function<std::optional<psdtext::PositionedImageRaster>(size_t)>;
    ViewportResources();
    ~ViewportResources();
    void Reset() noexcept;
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    size_t RetainedBytes() const noexcept;
#endif
    std::shared_ptr<const ViewportScene> Prepare(
        const std::shared_ptr<const psdtext::Document>& document,
        std::span<const size_t> changedText,
        std::span<const ViewportTranslation> translations,
        const TextRaster& rasterizeText,
        const std::function<bool()>& canceled,
        std::string& reason,
        std::optional<psdtext::LayerRasterRequest> sampling = std::nullopt,
        bool warmShader = true,
        std::span<const ViewportLayerOverride> overrides = {});
private:
    struct State;
    std::unique_ptr<State> state_;
};

#if defined(QIEWER_ENABLE_TEST_HOOKS)
struct ViewportCacheStats {
    size_t uploadedBytes;
    size_t retainedSurfaceBytes;
    uint64_t backdropHits;
    uint64_t groupHits;
};
#endif

class ViewportCompositor {
public:
    ViewportCompositor();
    ~ViewportCompositor();
    // Called inside the existing D2D draw. The graph is cropped to the visible
    // physical viewport. No CPU readback is needed to present its output.
    HRESULT Draw(ID2D1DeviceContext* context, std::shared_ptr<const ViewportScene> scene,
        D2D1_RECT_F document, D2D1_RECT_F viewport, bool interactive);
    void Reset() noexcept;
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    uint64_t UploadCount() const noexcept;
    ViewportCacheStats CacheStats() const noexcept;
#endif
private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace qiewer::psdedit
