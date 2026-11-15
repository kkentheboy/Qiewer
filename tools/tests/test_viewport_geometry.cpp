#include "../../src/viewport_geometry.h"
#include "../../src/raster_viewport_geometry.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>

namespace {

int failures = 0;

void Check(bool condition, const char* expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "CHECK failed at line %d: %s\n", line, expression);
        ++failures;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

bool Nearly(float left, float right) {
    return std::fabs(left - right) < 0.001f;
}

fasticc::ViewportGeometryInput BaseInput() {
    fasticc::ViewportGeometryInput input;
    input.client = {0.0f, 0.0f, 1200.0f, 800.0f};
    input.uiScale = 1.0f;
    input.toolbarBase = {{250.0f, 744.0f, 950.0f, 788.0f}, 60.0f};
    input.hasBitmap = true;
    input.image = {1600.0f, 800.0f};
    return input;
}

void TestFitGeometry() {
    auto input = BaseInput();
    input.fitMode = true;
    input.pan = {999.0f, -999.0f};
    const auto geometry = fasticc::BuildViewportGeometry(input);
    CHECK(Nearly(geometry.imageViewport.bottom, 740.0f));
    CHECK(Nearly(geometry.fitViewport.left, 18.0f));
    CHECK(Nearly(geometry.fitViewport.top, 18.0f));
    CHECK(Nearly(geometry.fitViewport.right, 1182.0f));
    CHECK(Nearly(geometry.fitViewport.bottom, 782.0f));
    CHECK(Nearly(geometry.overlaySafeViewport.bottom, 736.0f));
    CHECK(Nearly(geometry.fitScale, 0.7275f));
    CHECK(Nearly(geometry.scale, geometry.fitScale));
    CHECK(Nearly(geometry.pan.x, 0.0f));
    CHECK(Nearly(geometry.pan.y, 0.0f));
    CHECK(Nearly(geometry.destination.left, 18.0f));
    CHECK(Nearly(geometry.destination.top, 109.0f));
    CHECK(Nearly(geometry.destination.right, 1182.0f));
    CHECK(Nearly(geometry.destination.bottom, 691.0f));
}

void TestZoomAndClamp() {
    auto input = BaseInput();
    input.fitMode = false;
    input.actualZoom = 1.0f;
    input.pan = {999.0f, -999.0f};
    const auto geometry = fasticc::BuildViewportGeometry(input);
    CHECK(Nearly(geometry.destination.left, 0.0f));
    CHECK(Nearly(geometry.destination.top, 0.0f));
    CHECK(Nearly(geometry.pan.x, 200.0f));
    CHECK(Nearly(geometry.pan.y, 0.0f));
    CHECK(Nearly(geometry.destination.right, 1600.0f));
    CHECK(Nearly(geometry.destination.bottom, 800.0f));

    input.image = {500.0f, 400.0f};
    input.pan = {50.0f, -50.0f};
    const auto small = fasticc::BuildViewportGeometry(input);
    CHECK(Nearly(small.pan.x, 0.0f));
    CHECK(Nearly(small.pan.y, 0.0f));
}

void TestOverlayStabilityAndMap() {
    auto input = BaseInput();
    input.fitMode = false;
    input.actualZoom = 1.0f;
    input.pan = {100.0f, 0.0f};
    const auto zoomed = fasticc::BuildViewportGeometry(input);
    input.pan = {-100.0f, 0.0f};
    const auto moved = fasticc::BuildViewportGeometry(input);
    CHECK(Nearly(zoomed.overlaySafeViewport.bottom, moved.overlaySafeViewport.bottom));
    const auto topLeft = fasticc::MapScreenToImage(zoomed, input.image,
        {zoomed.destination.left - 50.0f, zoomed.destination.top - 50.0f});
    const auto bottomRight = fasticc::MapScreenToImage(zoomed, input.image,
        {zoomed.destination.right + 50.0f, zoomed.destination.bottom + 50.0f});
    CHECK(Nearly(topLeft.x, 0.0f));
    CHECK(Nearly(topLeft.y, 0.0f));
    CHECK(Nearly(bottomRight.x, input.image.width));
    CHECK(Nearly(bottomRight.y, input.image.height));
}

void TestDpiAndMissingBitmap() {
    auto input = BaseInput();
    input.uiScale = 1.25f;
    input.toolbarBase = {{250.0f, 700.0f, 950.0f, 755.0f}, 60.0f};
    const auto dpi = fasticc::BuildViewportGeometry(input);
    CHECK(Nearly(dpi.imageViewport.bottom, 725.0f));
    CHECK(Nearly(dpi.fitViewport.left, 23.0f));
    CHECK(Nearly(dpi.overlaySafeViewport.bottom, 690.0f));

    input.hasBitmap = false;
    input.fitMode = false;
    input.pan = {50.0f, 50.0f};
    const auto missing = fasticc::BuildViewportGeometry(input);
    CHECK(Nearly(missing.fitScale, 1.0f));
    CHECK(Nearly(missing.pan.x, 0.0f));
    CHECK(Nearly(missing.pan.y, 0.0f));
}

void TestPdfSearchPanelFitSpace() {
    for (const float dpi : {1.0f, 1.5f, 2.0f}) {
        auto input = BaseInput();
        input.uiScale = dpi;
        input.image = {800.0f, 1200.0f};
        const auto closed = fasticc::BuildViewportGeometry(input);
        input.fitTopPanelBottom = 66.0f * dpi;
        const auto search = fasticc::BuildViewportGeometry(input);
        CHECK(search.destination.top + 0.001f >= input.fitTopPanelBottom);
        CHECK(search.destination.bottom <= search.fitViewport.bottom + 0.001f);
        CHECK(search.fitScale < closed.fitScale);
        const auto origin = fasticc::MapScreenToImage(search, input.image,
            {search.destination.left, search.destination.top});
        CHECK(Nearly(origin.x, 0.0f) && Nearly(origin.y, 0.0f));
        input.fitMode = false;
        input.actualZoom = 1.25f;
        const auto zoomed = fasticc::BuildViewportGeometry(input);
        input.fitTopPanelBottom = 0.0f;
        const auto zoomedClosed = fasticc::BuildViewportGeometry(input);
        CHECK(Nearly(zoomed.destination.top, zoomedClosed.destination.top));
        CHECK(Nearly(zoomed.destination.bottom, zoomedClosed.destination.bottom));
        input.fitMode = true;
        CHECK(Nearly(fasticc::BuildViewportGeometry(input).fitScale, closed.fitScale));
    }
}

void TestVerifiedRasterSourceGeometry() {
    const auto preview = fasticc::ResolveRasterViewDimensions(
        160u, 106u, 6000u, 4000u, true);
    const auto decoded = fasticc::ResolveRasterViewDimensions(
        3000u, 2000u, 6000u, 4000u, true);
    const auto unverified = fasticc::ResolveRasterViewDimensions(
        160u, 106u, 6000u, 4000u, false);
    CHECK(Nearly(preview.cx, 160.0f) && Nearly(preview.cy, 106.666664f));
    CHECK(Nearly(decoded.cx, 3000.0f) && Nearly(decoded.cy, 2000.0f));
    CHECK(Nearly(unverified.cx, 160.0f) && Nearly(unverified.cy, 106.0f));
    CHECK(Nearly(preview.cx / decoded.cx, preview.cy / decoded.cy));

    auto input = BaseInput();
    input.client = {0.0f, 0.0f, 3840.0f, 2054.0f};
    input.toolbarBase = {{0.0f, 0.0f, 0.0f, 0.0f}, 0.0f};
    input.fitMode = true;
    input.image = {preview.cx, preview.cy};
    const auto previewGeometry = fasticc::BuildViewportGeometry(input);
    input.image = {decoded.cx, decoded.cy};
    const auto decodedGeometry = fasticc::BuildViewportGeometry(input);
    CHECK(Nearly(previewGeometry.destination.left, decodedGeometry.destination.left));
    CHECK(Nearly(previewGeometry.destination.top, decodedGeometry.destination.top));
    CHECK(Nearly(previewGeometry.destination.right, decodedGeometry.destination.right));
    CHECK(Nearly(previewGeometry.destination.bottom, decodedGeometry.destination.bottom));
}

void TestWheelZoomPerAxisCenteringAndAnchorRecalc() {
    const fasticc::RectF viewport{0.0f, 0.0f, 1000.0f, 800.0f};
    const float centerX = 500.0f;
    const float centerY = 400.0f;

    // 1. Wide image: X overflows (1600 > 1000), Y does not overflow (320 <= 800).
    {
        const fasticc::SizeF wideImage{2000.0f, 400.0f};
        const float scale = 0.8f;
        const fasticc::PointF anchorScreen{820.0f, 260.0f};
        const fasticc::PointF anchorImage{1850.0f, 90.0f};
        const auto stepped = fasticc::StepWheelZoomPanAndAnchor(
            viewport, wideImage, scale, anchorScreen, anchorImage, {500.0f, 400.0f});
        // Y is <= viewportHeight even with unlocked overscroll allowance: must stay centered.
        CHECK(Nearly(stepped.maxPan.y, 0.0f));
        CHECK(Nearly(stepped.pan.y, 0.0f));
        CHECK(stepped.clampedY);
        const float expectedAnchorY = std::clamp(
            wideImage.height * 0.5f + (anchorScreen.y - centerY - stepped.pan.y) / scale,
            0.0f, wideImage.height);
        CHECK(Nearly(stepped.anchorImage.y, expectedAnchorY));
    }

    // 2. Tall image: Y overflows (1600 > 800), X does not overflow (320 <= 1000).
    {
        const fasticc::SizeF tallImage{400.0f, 2000.0f};
        const float scale = 0.8f;
        const fasticc::PointF anchorScreen{310.0f, 680.0f};
        const fasticc::PointF anchorImage{80.0f, 1750.0f};
        const auto stepped = fasticc::StepWheelZoomPanAndAnchor(
            viewport, tallImage, scale, anchorScreen, anchorImage);
        CHECK(Nearly(stepped.maxPan.x, 0.0f));
        CHECK(Nearly(stepped.pan.x, 0.0f));
        CHECK(stepped.clampedX);
        const float expectedAnchorX = std::clamp(
            tallImage.width * 0.5f + (anchorScreen.x - centerX - stepped.pan.x) / scale,
            0.0f, tallImage.width);
        CHECK(Nearly(stepped.anchorImage.x, expectedAnchorX));
        CHECK(Nearly(stepped.maxPan.y, 400.0f));
        CHECK(stepped.pan.y >= -400.0f && stepped.pan.y <= 400.0f);
    }

    // 3. Dual-axis overflow with edge clamping and inverse anchor recalculation.
    {
        const fasticc::SizeF image{1000.0f, 800.0f};
        const float scale = 1.5f;  // scaled: 1500 x 1200 -> maxPan = (250, 200)
        const fasticc::PointF anchorScreen{950.0f, 760.0f};
        const fasticc::PointF anchorImage{990.0f, 790.0f};
        const auto stepped = fasticc::StepWheelZoomPanAndAnchor(
            viewport, image, scale, anchorScreen, anchorImage);
        CHECK(Nearly(stepped.maxPan.x, 250.0f));
        CHECK(Nearly(stepped.maxPan.y, 200.0f));
        CHECK(stepped.clampedX && Nearly(stepped.pan.x, -250.0f));
        CHECK(stepped.clampedY && Nearly(stepped.pan.y, -200.0f));
        const float expectedX = image.width * 0.5f + (anchorScreen.x - centerX - stepped.pan.x) / scale;
        const float expectedY = image.height * 0.5f + (anchorScreen.y - centerY - stepped.pan.y) / scale;
        CHECK(Nearly(stepped.anchorImage.x, expectedX));
        CHECK(Nearly(stepped.anchorImage.y, expectedY));

        // Re-stepping at the same scale with the recalculated anchor produces the exact clamped pan without drift.
        const auto restepped = fasticc::StepWheelZoomPanAndAnchor(
            viewport, image, scale, anchorScreen, stepped.anchorImage);
        CHECK(!restepped.clampedX && !restepped.clampedY);
        CHECK(Nearly(restepped.pan.x, stepped.pan.x));
        CHECK(Nearly(restepped.pan.y, stepped.pan.y));
    }
}

void TestWheelZoomGroupReanchorThreshold() {
    const fasticc::PointF origin{400.0f, 300.0f};
    // At 100% DPI (uiScale = 1.0), 10 DIP == 10 px.
    CHECK(fasticc::ShouldReuseWheelZoomGroupAnchor(origin, {406.0f, 308.0f}, 1.0f));   // dist = 10.0 <= 10
    CHECK(!fasticc::ShouldReuseWheelZoomGroupAnchor(origin, {407.0f, 308.0f}, 1.0f));  // dist > 10

    // At 150% DPI (uiScale = 1.5), 10 DIP == 15 px.
    CHECK(fasticc::ShouldReuseWheelZoomGroupAnchor(origin, {409.0f, 312.0f}, 1.5f));   // dist = 15.0 <= 15
    CHECK(!fasticc::ShouldReuseWheelZoomGroupAnchor(origin, {410.0f, 312.0f}, 1.5f));  // dist > 15
}

}  // namespace

int main() {
    TestFitGeometry();
    TestZoomAndClamp();
    TestOverlayStabilityAndMap();
    TestDpiAndMissingBitmap();
    TestPdfSearchPanelFitSpace();
    TestVerifiedRasterSourceGeometry();
    TestWheelZoomPerAxisCenteringAndAnchorRecalc();
    TestWheelZoomGroupReanchorThreshold();
    if (failures != 0) {
        std::fprintf(stderr, "%d viewport geometry checks failed\n", failures);
        return 1;
    }
    std::puts("PASS: viewport geometry");
    return 0;
}
