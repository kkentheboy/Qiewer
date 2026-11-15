#include "../../src/split_geometry.h"
#include "../../src/split_session.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>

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

bool ContainsExpanded(
    const fasticc::SplitGeometryRectF& rect,
    fasticc::SplitGeometryPointF point,
    float margin) {
    return point.x >= rect.left - margin && point.x <= rect.right + margin &&
        point.y >= rect.top - margin && point.y <= rect.bottom + margin;
}

bool IsInside(
    const fasticc::SplitGeometryRectF& outer,
    const fasticc::SplitGeometryRectF& inner) {
    return inner.left >= outer.left && inner.top >= outer.top &&
        inner.right <= outer.right && inner.bottom <= outer.bottom;
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

std::optional<std::size_t> FindBoundary(
    const fasticc::SplitSession& session,
    fasticc::SplitOrientation orientation,
    int center) {
    const auto& boundaries = session.Boundaries();
    for (std::size_t index = 0; index < boundaries.size(); ++index) {
        if (boundaries[index].orientation == orientation && boundaries[index].Center() == center) {
            return index;
        }
    }
    return std::nullopt;
}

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

void TestSplitLensCornerAvoidanceAndViewportFit() {
    using namespace fasticc;
    const SplitGeometryRectF viewport{0.0f, 0.0f, 1000.0f, 700.0f};
    constexpr float kEnterDistance = 10.0f;

    const auto defaultPosition = PlaceSplitLensCard(viewport, {400.0f, 300.0f}, {400.0f, 300.0f},
        280.0f, 0.66f, 96.0f, 12.0f, 4.0f, kEnterDistance, 24.0f,
        SplitLensCorner::TopRight);
    CHECK(defaultPosition.valid);
    CHECK(defaultPosition.corner == SplitLensCorner::TopRight);
    CHECK(IsInside(viewport, defaultPosition.card));
    CHECK(IsInside(defaultPosition.card, defaultPosition.image));

    // The current sample point and the cursor are both protected. The lens
    // moves from the default top-right corner when either one would be covered.
    const auto cursorAvoidance = PlaceSplitLensCard(viewport, {850.0f, 70.0f}, {850.0f, 70.0f},
        280.0f, 0.66f, 96.0f, 12.0f, 4.0f, kEnterDistance, 24.0f,
        SplitLensCorner::TopRight);
    CHECK(cursorAvoidance.valid);
    CHECK(cursorAvoidance.corner == SplitLensCorner::BottomRight);
    CHECK(!ContainsExpanded(cursorAvoidance.card, {850.0f, 70.0f}, kEnterDistance));

    const auto focusAvoidance = PlaceSplitLensCard(viewport, {400.0f, 300.0f}, {850.0f, 70.0f},
        280.0f, 0.66f, 96.0f, 12.0f, 4.0f, kEnterDistance, 24.0f,
        SplitLensCorner::TopRight);
    CHECK(focusAvoidance.valid);
    CHECK(focusAvoidance.corner == SplitLensCorner::BottomRight);
    CHECK(!ContainsExpanded(focusAvoidance.card, {400.0f, 300.0f}, kEnterDistance));
    CHECK(!ContainsExpanded(focusAvoidance.card, {850.0f, 70.0f}, kEnterDistance));

    const SplitGeometryRectF narrowViewport{0.0f, 0.0f, 300.0f, 180.0f};
    const auto narrow = PlaceSplitLensCard(narrowViewport, {150.0f, 90.0f}, {150.0f, 90.0f},
        260.0f, 0.66f, 72.0f, 10.0f, 3.0f, kEnterDistance, 24.0f,
        SplitLensCorner::TopRight);
    CHECK(narrow.valid);
    CHECK(narrow.card.right - narrow.card.left < 242.0f);
    CHECK(IsInside(narrowViewport, narrow.card));
    CHECK(!ContainsExpanded(narrow.card, {150.0f, 90.0f}, kEnterDistance));
}

void TestSplitLensHysteresis() {
    using namespace fasticc;
    const SplitGeometryRectF viewport{0.0f, 0.0f, 1000.0f, 700.0f};
    constexpr float kEnterDistance = 10.0f;
    constexpr float kExitDistance = 24.0f;
    const auto defaultPosition = PlaceSplitLensCard(viewport, {400.0f, 300.0f}, {400.0f, 300.0f},
        280.0f, 0.66f, 96.0f, 12.0f, 4.0f, kEnterDistance, kExitDistance,
        SplitLensCorner::TopRight);
    CHECK(defaultPosition.valid);

    const float topRightEdge = defaultPosition.card.left;
    const auto insideReturnBand = PlaceSplitLensCard(viewport,
        {topRightEdge - 15.0f, 100.0f}, {topRightEdge - 15.0f, 100.0f},
        280.0f, 0.66f, 96.0f, 12.0f, 4.0f, kEnterDistance, kExitDistance,
        SplitLensCorner::BottomRight);
    CHECK(insideReturnBand.valid);
    CHECK(insideReturnBand.corner == SplitLensCorner::BottomRight);

    const auto beyondReturnBand = PlaceSplitLensCard(viewport,
        {topRightEdge - 30.0f, 100.0f}, {topRightEdge - 30.0f, 100.0f},
        280.0f, 0.66f, 96.0f, 12.0f, 4.0f, kEnterDistance, kExitDistance,
        SplitLensCorner::BottomRight);
    CHECK(beyondReturnBand.valid);
    CHECK(beyondReturnBand.corner == SplitLensCorner::TopRight);

    const auto enteredAvoidanceBand = PlaceSplitLensCard(viewport,
        {topRightEdge - 5.0f, 100.0f}, {topRightEdge - 5.0f, 100.0f},
        280.0f, 0.66f, 96.0f, 12.0f, 4.0f, kEnterDistance, kExitDistance,
        SplitLensCorner::TopRight);
    CHECK(enteredAvoidanceBand.valid);
    CHECK(enteredAvoidanceBand.corner == SplitLensCorner::BottomRight);
}

void TestSplitSessionSelectionLifecycle() {
    using namespace fasticc;

    SplitDetectionResult initial;
    initial.kind = SplitLayoutKind::Grid;
    initial.sourceWidth = 100u;
    initial.sourceHeight = 100u;
    initial.boundaries = {
        {SplitOrientation::Horizontal, SplitBoundaryType::DirectCut, 60, 60},
        {SplitOrientation::Vertical, SplitBoundaryType::DirectCut, 20, 20},
        {SplitOrientation::Vertical, SplitBoundaryType::DirectCut, 70, 70},
    };

    SplitSession session;
    session.Reset(initial);
    CHECK(!session.SelectedBoundary().has_value());
    CHECK(!session.DeleteSelectedBoundary());
    CHECK(!session.SelectBoundary(999u));
    CHECK(!session.SelectedBoundary().has_value());

    const auto selectedLine = FindBoundary(session, SplitOrientation::Vertical, 70);
    CHECK(selectedLine.has_value());
    CHECK(session.SelectBoundary(*selectedLine));
    CHECK(session.SelectedBoundary().has_value());

    // Adding a line before the selected one sorts the vector and must keep
    // selection attached to the same visual line rather than its old index.
    CHECK(session.AddBoundary({SplitOrientation::Vertical, SplitBoundaryType::DirectCut, 10, 10}));
    auto selected = session.SelectedBoundary();
    CHECK(selected.has_value());
    CHECK(session.Boundaries()[*selected].Center() == 70);

    // Removing an earlier boundary shifts indices, but must not retarget Delete
    // to the next line.
    const auto horizontal = FindBoundary(session, SplitOrientation::Horizontal, 60);
    CHECK(horizontal.has_value());
    CHECK(session.DeleteBoundary(*horizontal));
    selected = session.SelectedBoundary();
    CHECK(selected.has_value());
    CHECK(session.Boundaries()[*selected].Center() == 70);

    const SplitBoundary beforeDrag = session.Boundaries()[*selected];
    const SplitBoundary afterDrag{
        SplitOrientation::Vertical, SplitBoundaryType::DirectCut, 80, 80};
    CHECK(session.CommitDraggedBoundary(*selected, beforeDrag, afterDrag));
    selected = session.SelectedBoundary();
    CHECK(selected.has_value());
    CHECK(session.Boundaries()[*selected].Center() == 80);

    // Undo restores the previous line.  The post-drag selection is stale and
    // is cleared instead of pointing at an unrelated boundary.
    CHECK(session.Undo());
    CHECK(!session.SelectedBoundary().has_value());
    CHECK(FindBoundary(session, SplitOrientation::Vertical, 70).has_value());

    const auto restoredLine = FindBoundary(session, SplitOrientation::Vertical, 70);
    CHECK(restoredLine.has_value());
    CHECK(session.SelectBoundary(*restoredLine));
    CHECK(session.DeleteSelectedBoundary());
    CHECK(!session.SelectedBoundary().has_value());
    CHECK(session.Undo());
    CHECK(FindBoundary(session, SplitOrientation::Vertical, 70).has_value());
    CHECK(!session.SelectedBoundary().has_value());

    // Redetection and a new source reset are new boundary identities, even if
    // coordinates happen to match an old line.
    const auto redetectLine = FindBoundary(session, SplitOrientation::Vertical, 70);
    CHECK(redetectLine.has_value());
    CHECK(session.SelectBoundary(*redetectLine));
    session.ReplaceDetection(initial, true);
    CHECK(!session.SelectedBoundary().has_value());
    session.Reset(initial);
    CHECK(!session.SelectedBoundary().has_value());
}

void TestSelectionDoesNotJumpAcrossAdjacentUndoLines() {
    using namespace fasticc;

    SplitDetectionResult initial;
    initial.kind = SplitLayoutKind::WideImage;
    initial.sourceWidth = 100u;
    initial.sourceHeight = 100u;
    initial.boundaries = {
        {SplitOrientation::Vertical, SplitBoundaryType::DirectCut, 20, 20},
        {SplitOrientation::Vertical, SplitBoundaryType::DirectCut, 22, 22},
    };

    // An edit that moves the selected line onto a neighboring line keeps the
    // surviving visual line selected after normalization.  This is the only
    // path that is allowed to use the one-pixel merged-line fallback.
    SplitSession merged;
    merged.Reset(initial);
    const auto mergedIndex = FindBoundary(merged, SplitOrientation::Vertical, 22);
    CHECK(mergedIndex.has_value());
    CHECK(merged.SelectBoundary(*mergedIndex));
    const SplitBoundary mergedBefore = merged.Boundaries()[*mergedIndex];
    CHECK(merged.CommitDraggedBoundary(
        *mergedIndex, mergedBefore,
        {SplitOrientation::Vertical, SplitBoundaryType::DirectCut, 21, 21}));
    const auto mergedSelection = merged.SelectedBoundary();
    CHECK(mergedSelection.has_value());
    CHECK(merged.Boundaries()[*mergedSelection].Center() == 20);

    SplitSession session;
    session.Reset(initial);
    const auto selected = FindBoundary(session, SplitOrientation::Vertical, 20);
    CHECK(selected.has_value());
    CHECK(session.SelectBoundary(*selected));

    // The dragged line at 21 merges with the existing 22 line during
    // normalization.  It remains selected by its exact normalized identity.
    const SplitBoundary before = session.Boundaries()[*selected];
    CHECK(session.CommitDraggedBoundary(
        *selected, before,
        {SplitOrientation::Vertical, SplitBoundaryType::DirectCut, 21, 21}));
    auto current = session.SelectedBoundary();
    CHECK(current.has_value());
    CHECK(session.Boundaries()[*current].Center() == 21);

    // Undo restores 20 and 22.  Neither is the selected 21 line, so the
    // stale selection must clear instead of using a broad +/-1 fallback to
    // select the neighboring 20 line.
    CHECK(session.Undo());
    CHECK(!session.SelectedBoundary().has_value());
    CHECK(FindBoundary(session, SplitOrientation::Vertical, 20).has_value());
    CHECK(FindBoundary(session, SplitOrientation::Vertical, 22).has_value());
}

void TestExactBlankSliceClassification() {
    using namespace fasticc;
    std::vector<std::uint8_t> pixels(4u * 3u * 4u, 255u);
    const SplitImageView view{4u, 3u, 16u, pixels.data()};
    const SplitRect rect{1, 1, 4, 3};
    CHECK(IsSolidBlackOrWhiteSplitRect(view, rect));
    // Pixels outside the actual inset export rectangle do not participate.
    pixels[0] = 20u;
    CHECK(IsSolidBlackOrWhiteSplitRect(view, rect));
    pixels.back() = 254u;
    CHECK(!IsSolidBlackOrWhiteSplitRect(view, rect));
    pixels.back() = 255u;
    pixels[pixels.size() - 2u] = 254u;
    CHECK(!IsSolidBlackOrWhiteSplitRect(view, rect));
    for (std::size_t i = 0; i < pixels.size(); i += 4u) {
        pixels[i] = pixels[i + 1u] = pixels[i + 2u] = 0u;
        pixels[i + 3u] = 255u;
    }
    CHECK(IsSolidBlackOrWhiteSplitRect(view, rect));
    pixels[pixels.size() - 4u] = 1u;
    CHECK(!IsSolidBlackOrWhiteSplitRect(view, rect));
    pixels[pixels.size() - 4u] = 0u;
    pixels.back() = 0u;
    CHECK(!IsSolidBlackOrWhiteSplitRect(view, rect));
    CHECK(!IsSolidBlackOrWhiteSplitRect(view, {0, 0, 5, 3}));
    CHECK(!IsSolidBlackOrWhiteSplitRect(view, {0, 0, 0, 3}));
    CHECK(!IsSolidBlackOrWhiteSplitRect({4u, 3u, 15u, pixels.data()}, rect));
}

void TestSplitLayoutTransitionsAndBoundaryNormalization() {
    using namespace fasticc;

    SplitDetectionResult gridInit;
    gridInit.kind = SplitLayoutKind::Grid;
    gridInit.sourceWidth = 200u;
    gridInit.sourceHeight = 300u;
    gridInit.boundaries = {
        {SplitOrientation::Horizontal, SplitBoundaryType::DirectCut, 150, 150},
        {SplitOrientation::Vertical, SplitBoundaryType::DirectCut, 100, 100},
    };

    SplitSession session;
    session.Reset(gridInit);
    CHECK(session.Detection().kind == SplitLayoutKind::Grid);
    CHECK(session.Detection().rows == 2);
    CHECK(session.Detection().cols == 2);

    // Deleting the last vertical boundary collapses Grid -> LongImage (2x1).
    const auto verticalIdx = FindBoundary(session, SplitOrientation::Vertical, 100);
    CHECK(verticalIdx.has_value());
    CHECK(session.DeleteBoundary(*verticalIdx));
    CHECK(session.Detection().kind == SplitLayoutKind::LongImage);
    CHECK(session.Detection().rows == 2);
    CHECK(session.Detection().cols == 1);
    CHECK(session.ManualEdited());

    // Undo restores the 2x2 Grid.
    CHECK(session.Undo());
    CHECK(session.Detection().kind == SplitLayoutKind::Grid);
    CHECK(session.Detection().rows == 2);
    CHECK(session.Detection().cols == 2);
    CHECK(!session.ManualEdited());

    // Deleting the last horizontal boundary collapses Grid -> WideImage (1x2).
    const auto horizontalIdx = FindBoundary(session, SplitOrientation::Horizontal, 150);
    CHECK(horizontalIdx.has_value());
    CHECK(session.DeleteBoundary(*horizontalIdx));
    CHECK(session.Detection().kind == SplitLayoutKind::WideImage);
    CHECK(session.Detection().rows == 1);
    CHECK(session.Detection().cols == 2);

    // Adding a horizontal boundary back transitions WideImage -> Grid (2x2).
    CHECK(session.AddBoundary({SplitOrientation::Horizontal, SplitBoundaryType::DirectCut, 120, 120}));
    CHECK(session.Detection().kind == SplitLayoutKind::Grid);
    CHECK(session.Detection().rows == 2);
    CHECK(session.Detection().cols == 2);

    // Dragging a boundary preserves layout and updates coordinates.
    const auto draggedIdx = FindBoundary(session, SplitOrientation::Horizontal, 120);
    CHECK(draggedIdx.has_value());
    const SplitBoundary beforeDrag = session.Boundaries()[*draggedIdx];
    const SplitBoundary afterDrag{SplitOrientation::Horizontal, SplitBoundaryType::DirectCut, 140, 140};
    CHECK(session.CommitDraggedBoundary(*draggedIdx, beforeDrag, afterDrag));
    CHECK(session.Detection().kind == SplitLayoutKind::Grid);
    CHECK(FindBoundary(session, SplitOrientation::Horizontal, 140).has_value());

    // Out-of-bounds and duplicate DirectCut boundaries clamp to [1, extent - 1]
    // and deduplicate so PreviewRects matches rows * cols.
    SplitDetectionResult noisy;
    noisy.kind = SplitLayoutKind::Grid;
    noisy.sourceWidth = 120u;
    noisy.sourceHeight = 80u;
    noisy.boundaries = {
        {SplitOrientation::Vertical, SplitBoundaryType::DirectCut, -10, -10},
        {SplitOrientation::Vertical, SplitBoundaryType::DirectCut, 1, 1},
        {SplitOrientation::Vertical, SplitBoundaryType::DirectCut, 999, 999},
    };
    session.ReplaceDetection(noisy, true);
    CHECK(session.Detection().kind == SplitLayoutKind::WideImage);
    CHECK(session.Detection().rows == 1);
    CHECK(session.Detection().cols == 3);
    CHECK(session.Boundaries().size() == 2u);
    CHECK(session.Boundaries()[0].Center() == 1);
    CHECK(session.Boundaries()[1].Center() == 119);
    CHECK(session.PreviewRects().size() == 3u);

    // A 0-boundary Grid result resolves by aspect ratio (120 > 80 -> WideImage, 80 <= 120 -> LongImage).
    SplitDetectionResult emptyLandscape;
    emptyLandscape.kind = SplitLayoutKind::Grid;
    emptyLandscape.sourceWidth = 120u;
    emptyLandscape.sourceHeight = 80u;
    session.Reset(emptyLandscape);
    CHECK(session.Detection().kind == SplitLayoutKind::WideImage);
    CHECK(session.Detection().rows == 1);
    CHECK(session.Detection().cols == 1);

    SplitDetectionResult emptySquare;
    emptySquare.kind = SplitLayoutKind::Grid;
    emptySquare.sourceWidth = 100u;
    emptySquare.sourceHeight = 100u;
    session.Reset(emptySquare);
    CHECK(session.Detection().kind == SplitLayoutKind::LongImage);
    CHECK(session.Detection().rows == 1);
    CHECK(session.Detection().cols == 1);
}

}  // namespace

int main() {
    TestExactBlankSliceClassification();
    TestScreenToSource();
    TestSourceToScreen();
    TestDegenerateDestinationIsFinite();
    TestSplitLensCornerAvoidanceAndViewportFit();
    TestSplitLensHysteresis();
    TestSplitSessionSelectionLifecycle();
    TestSelectionDoesNotJumpAcrossAdjacentUndoLines();
    TestSplitLayoutTransitionsAndBoundaryNormalization();
    return gFailures == 0 ? 0 : 1;
}
