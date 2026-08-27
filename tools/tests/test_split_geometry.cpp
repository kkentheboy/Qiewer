#include "../../src/split_geometry.h"

#include <cmath>
#include <cstdio>

namespace {

int gFailures = 0;

void Check(bool condition, const char* expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "CHECK failed: %s (line %d)\n", expression, line);
        ++gFailures;
    }
}

bool NearlyEqual(float left, float right) {
    return std::fabs(left - right) < 0.001f;
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

void TestScreenToSource() {
    const fasticc::SplitGeometryRectF destination{100.0f, 50.0f, 500.0f, 250.0f};
    const fasticc::SplitSourceSize source{800u, 400u};

    const auto center = fasticc::SplitScreenToSource(destination, source, {300.0f, 150.0f});
    CHECK(NearlyEqual(center.x, 400.0f));
    CHECK(NearlyEqual(center.y, 200.0f));

    const auto outside = fasticc::SplitScreenToSource(destination, source, {-1.0f, 999.0f});
    CHECK(NearlyEqual(outside.x, 0.0f));
    CHECK(NearlyEqual(outside.y, 399.0f));

    const auto unavailable = fasticc::SplitScreenToSource(destination, {}, {300.0f, 150.0f});
    CHECK(NearlyEqual(unavailable.x, 0.0f));
    CHECK(NearlyEqual(unavailable.y, 0.0f));
}

void TestSourceToScreen() {
    const fasticc::SplitGeometryRectF destination{100.0f, 50.0f, 500.0f, 250.0f};
    const fasticc::SplitSourceSize source{800u, 400u};

    const auto center = fasticc::SplitSourceToScreen(destination, source, {400.0f, 200.0f});
    CHECK(NearlyEqual(center.x, 300.0f));
    CHECK(NearlyEqual(center.y, 150.0f));

    const auto unavailable = fasticc::SplitSourceToScreen(destination, {}, {400.0f, 200.0f});
    CHECK(NearlyEqual(unavailable.x, destination.left));
    CHECK(NearlyEqual(unavailable.y, destination.top));
}

void TestDegenerateDestinationIsFinite() {
    const fasticc::SplitGeometryRectF destination{10.0f, 20.0f, 10.0f, 20.0f};
    const auto point = fasticc::SplitScreenToSource(destination, {5u, 7u}, {10.0f, 20.0f});
    CHECK(std::isfinite(point.x));
    CHECK(std::isfinite(point.y));
    CHECK(NearlyEqual(point.x, 0.0f));
    CHECK(NearlyEqual(point.y, 0.0f));
}

}  // namespace

int main() {
    TestScreenToSource();
    TestSourceToScreen();
    TestDegenerateDestinationIsFinite();
    return gFailures == 0 ? 0 : 1;
}
