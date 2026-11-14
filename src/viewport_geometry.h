#pragma once

namespace fasticc {

struct RectF {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
};

struct SizeF {
    float width = 0.0f;
    float height = 0.0f;
};

struct PointF {
    float x = 0.0f;
    float y = 0.0f;
};

// The panel is already in client pixels (it mirrors ToolbarPanelBaseRect()).
// reservedHeight is expressed in DIPs and mirrors CurrentToolbarHeight().
struct ToolbarBaseGeometry {
    RectF panel;
    float reservedHeight = 60.0f;
};

struct ViewportGeometryInput {
    RectF client;
    float uiScale = 1.0f;
    ToolbarBaseGeometry toolbarBase;
    bool fitMode = true;
    bool hasBitmap = false;
    SizeF image;
    float actualZoom = 1.0f;
    PointF pan;
    // Client-pixel lower edge of a visible top panel, including its gutter.
    // Only Fit reserves this space; zoom/pan retain the full canvas.
    float fitTopPanelBottom = 0.0f;
};

struct ViewportGeometry {
    RectF canvas;
    RectF imageViewport;
    RectF fitViewport;
    RectF overlaySafeViewport;
    RectF destination;
    float fitScale = 1.0f;
    float scale = 1.0f;
    PointF pan;
};

// Pure equivalent of the normal-image viewport rules in ViewerApp. It does not
// decide toolbar layout; callers supply the stable base panel and reserved height.
ViewportGeometry BuildViewportGeometry(const ViewportGeometryInput& input) noexcept;

// Equivalent to ScreenToImagePoint: coordinates are clamped to image bounds.
PointF MapScreenToImage(const ViewportGeometry& geometry, SizeF image, PointF screen) noexcept;

inline constexpr float kBrowseWheelZoomReanchorThresholdDip = 10.0f;

struct WheelZoomPanAnchorResult {
    PointF unclampedPan;
    PointF pan;
    PointF maxPan;
    PointF anchorImage;
    bool clampedX = false;
    bool clampedY = false;
};

// Pure per-axis wheel-zoom pan calculation, centering/clamping, and clamped-axis
// anchor recalculation. An axis whose scaled extent is <= the viewport extent is
// strictly centered (maxPan == 0, pan == 0); an overflowing axis is clamped to
// [-maxPan, maxPan]. Any clamped axis recomputes its image-space anchor so
// subsequent zoom steps remain anchored under anchorScreen without jumping.
WheelZoomPanAnchorResult StepWheelZoomPanAndAnchor(
    const RectF& panViewport,
    SizeF image,
    float scale,
    PointF anchorScreen,
    PointF anchorImage,
    PointF extraOverscrollMaxPan = {}) noexcept;

// Within an active 180 ms browse-wheel group, keep the group's screen/image
// anchor when cursor drift is within thresholdDip (10 DIP); re-sample when the
// cursor moves farther than thresholdDip.
bool ShouldReuseWheelZoomGroupAnchor(
    PointF previousAnchorScreen,
    PointF candidateAnchorScreen,
    float uiScale,
    float thresholdDip = kBrowseWheelZoomReanchorThresholdDip) noexcept;

}  // namespace fasticc
