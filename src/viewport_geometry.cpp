#include "viewport_geometry.h"

#include <algorithm>
#include <cmath>

namespace fasticc {
namespace {

float SafeScale(float value) noexcept {
    return value > 0.0f ? value : 1.0f;
}

float Width(const RectF& rect) noexcept {
    return rect.right - rect.left;
}

float Height(const RectF& rect) noexcept {
    return rect.bottom - rect.top;
}

float RoundedUi(float value, float uiScale) noexcept {
    return std::floor(value * SafeScale(uiScale) + 0.5f);
}

bool HasImage(const SizeF& image) noexcept {
    return image.width > 0.0f && image.height > 0.0f;
}

RectF InsetFitViewport(RectF viewport, float margin) noexcept {
    if (Width(viewport) > margin * 2.0f + 1.0f) {
        viewport.left += margin;
        viewport.right -= margin;
    }
    if (Height(viewport) > margin * 2.0f + 1.0f) {
        viewport.top += margin;
        viewport.bottom -= margin;
    }
    return viewport;
}

}  // namespace

ViewportGeometry BuildViewportGeometry(const ViewportGeometryInput& input) noexcept {
    ViewportGeometry output;
    output.canvas = input.client;
    if (output.canvas.right <= output.canvas.left) output.canvas.right = output.canvas.left + 1.0f;
    if (output.canvas.bottom <= output.canvas.top) output.canvas.bottom = output.canvas.top + 1.0f;

    const float uiScale = SafeScale(input.uiScale);
    output.imageViewport = output.canvas;
    output.imageViewport.bottom = std::max(
        output.imageViewport.top + 1.0f,
        output.imageViewport.bottom - RoundedUi(input.toolbarBase.reservedHeight, uiScale));

    output.fitViewport = InsetFitViewport(output.canvas, RoundedUi(18.0f, uiScale));
    output.fitViewport.top = std::clamp(input.fitTopPanelBottom,
        output.fitViewport.top, std::max(output.fitViewport.top, output.fitViewport.bottom - 1.0f));
    output.overlaySafeViewport = output.imageViewport;
    output.overlaySafeViewport.bottom = std::min(
        output.overlaySafeViewport.bottom,
        std::floor(input.toolbarBase.panel.top - 8.0f * uiScale));
    output.overlaySafeViewport.bottom = std::max(
        output.overlaySafeViewport.top + 1.0f, output.overlaySafeViewport.bottom);

    if (input.hasBitmap && HasImage(input.image)) {
        output.fitScale = std::max(0.0001f, std::min(
            std::max(1.0f, Width(output.fitViewport)) / input.image.width,
            std::max(1.0f, Height(output.fitViewport)) / input.image.height));
    }
    output.scale = input.fitMode ? output.fitScale : std::max(0.0001f, input.actualZoom);

    output.pan = input.fitMode ? PointF{} : input.pan;
    if (!input.fitMode && input.hasBitmap && HasImage(input.image)) {
        const float imageWidth = input.image.width * output.scale;
        const float imageHeight = input.image.height * output.scale;
        const float maxX = std::max(0.0f, (imageWidth - Width(output.canvas)) * 0.5f);
        const float maxY = std::max(0.0f, (imageHeight - Height(output.canvas)) * 0.5f);
        output.pan.x = std::clamp(output.pan.x, -maxX, maxX);
        output.pan.y = std::clamp(output.pan.y, -maxY, maxY);
    } else if (!input.hasBitmap || !HasImage(input.image)) {
        output.pan = {};
    }

    const RectF& destinationViewport = input.fitMode ? output.fitViewport : output.canvas;
    const float destinationWidth = HasImage(input.image) ? input.image.width * output.scale : 0.0f;
    const float destinationHeight = HasImage(input.image) ? input.image.height * output.scale : 0.0f;
    const float centerX = (destinationViewport.left + destinationViewport.right) * 0.5f;
    const float centerY = (destinationViewport.top + destinationViewport.bottom) * 0.5f;
    output.destination.left = centerX - destinationWidth * 0.5f + output.pan.x;
    output.destination.top = centerY - destinationHeight * 0.5f + output.pan.y;
    output.destination.right = output.destination.left + destinationWidth;
    output.destination.bottom = output.destination.top + destinationHeight;
    return output;
}

PointF MapScreenToImage(const ViewportGeometry& geometry, SizeF image, PointF screen) noexcept {
    if (!HasImage(image)) return {};
    const float destinationWidth = std::max(0.0001f, Width(geometry.destination));
    const float destinationHeight = std::max(0.0001f, Height(geometry.destination));
    return {
        std::clamp((screen.x - geometry.destination.left) * image.width / destinationWidth,
            0.0f, image.width),
        std::clamp((screen.y - geometry.destination.top) * image.height / destinationHeight,
            0.0f, image.height)};
}

WheelZoomPanAnchorResult StepWheelZoomPanAndAnchor(
    const RectF& panViewport,
    SizeF image,
    float scale,
    PointF anchorScreen,
    PointF anchorImage,
    PointF extraOverscrollMaxPan) noexcept {
    WheelZoomPanAnchorResult result{};
    result.anchorImage = anchorImage;
    if (!HasImage(image)) return result;

    const float safeScale = std::max(0.0001f, scale);
    const float viewportWidth = std::max(1.0f, Width(panViewport));
    const float viewportHeight = std::max(1.0f, Height(panViewport));
    const float centerX = (panViewport.left + panViewport.right) * 0.5f;
    const float centerY = (panViewport.top + panViewport.bottom) * 0.5f;

    const float scaledWidth = image.width * safeScale;
    const float scaledHeight = image.height * safeScale;
    result.maxPan.x = scaledWidth > viewportWidth
        ? (scaledWidth - viewportWidth) * 0.5f + std::max(0.0f, extraOverscrollMaxPan.x)
        : 0.0f;
    result.maxPan.y = scaledHeight > viewportHeight
        ? (scaledHeight - viewportHeight) * 0.5f + std::max(0.0f, extraOverscrollMaxPan.y)
        : 0.0f;

    result.unclampedPan.x = anchorScreen.x - centerX -
        (anchorImage.x - image.width * 0.5f) * safeScale;
    result.unclampedPan.y = anchorScreen.y - centerY -
        (anchorImage.y - image.height * 0.5f) * safeScale;

    result.pan.x = std::clamp(result.unclampedPan.x, -result.maxPan.x, result.maxPan.x);
    result.pan.y = std::clamp(result.unclampedPan.y, -result.maxPan.y, result.maxPan.y);
    result.clampedX = std::fabs(result.pan.x - result.unclampedPan.x) > 0.0001f;
    result.clampedY = std::fabs(result.pan.y - result.unclampedPan.y) > 0.0001f;

    if (result.clampedX) {
        result.anchorImage.x = std::clamp(
            image.width * 0.5f + (anchorScreen.x - centerX - result.pan.x) / safeScale,
            0.0f,
            image.width);
    }
    if (result.clampedY) {
        result.anchorImage.y = std::clamp(
            image.height * 0.5f + (anchorScreen.y - centerY - result.pan.y) / safeScale,
            0.0f,
            image.height);
    }
    return result;
}

bool ShouldReuseWheelZoomGroupAnchor(
    PointF previousAnchorScreen,
    PointF candidateAnchorScreen,
    float uiScale,
    float thresholdDip) noexcept {
    const float thresholdPx = std::max(0.0f, thresholdDip) * SafeScale(uiScale);
    const float dx = candidateAnchorScreen.x - previousAnchorScreen.x;
    const float dy = candidateAnchorScreen.y - previousAnchorScreen.y;
    return (dx * dx + dy * dy) <= (thresholdPx * thresholdPx);
}

}  // namespace fasticc
