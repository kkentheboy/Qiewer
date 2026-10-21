#include "../../src/viewport_geometry.h"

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

}  // namespace

int main() {
    TestFitGeometry();
    TestZoomAndClamp();
    TestOverlayStabilityAndMap();
    TestDpiAndMissingBitmap();
    TestPdfSearchPanelFitSpace();
    if (failures != 0) {
        std::fprintf(stderr, "%d viewport geometry checks failed\n", failures);
        return 1;
    }
    std::puts("PASS: viewport geometry");
    return 0;
}
