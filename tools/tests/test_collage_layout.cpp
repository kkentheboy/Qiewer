#include "collage_layout.h"
#include "collage_session.h"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <set>
#include <vector>

namespace {

int gFailures = 0;

#define CHECK(expr)                                                               \
    do {                                                                          \
        if (!(expr)) {                                                            \
            std::cerr << "CHECK FAILED at line " << __LINE__ << ": " #expr "\n"; \
            ++gFailures;                                                          \
        }                                                                         \
    } while (false)

fasticc::CollageSourceItem MakeItem(
    std::uint64_t id,
    std::uint32_t w,
    std::uint32_t h) {
    fasticc::CollageSourceItem item;
    item.id = id;
    item.width = w;
    item.height = h;
    item.dimensionsReady = true;
    return item;
}

bool RectsOverlap(const fasticc::CollageRect& a, const fasticc::CollageRect& b) noexcept {
    return a.left < b.right && a.right > b.left && a.top < b.bottom && a.bottom > b.top;
}

void VerifyAllPlacedNoOverlap(const fasticc::CollageLayoutResult& layout, std::size_t count) {
    CHECK(layout.Valid());
    std::set<int> seenItems;
    for (std::size_t i = 0; i < layout.cells.size(); ++i) {
        const auto& c = layout.cells[i];
        CHECK(c.destRect.Width() > 0 && c.destRect.Height() > 0);
        CHECK(c.destRect.left >= 0 && c.destRect.top >= 0);
        CHECK(c.destRect.right <= layout.canvasWidth);
        CHECK(c.destRect.bottom <= layout.canvasHeight);
        if (c.itemIndex >= 0) {
            CHECK(static_cast<std::size_t>(c.itemIndex) < count);
            CHECK(seenItems.insert(c.itemIndex).second);
        }
        for (std::size_t j = i + 1; j < layout.cells.size(); ++j) {
            CHECK(!RectsOverlap(c.destRect, layout.cells[j].destRect));
        }
    }
    CHECK(seenItems.size() == count);
}

void TestGridRecommendation() {
    CHECK(fasticc::RecommendCollageGridDimensions(1u) == std::make_pair(1, 1));
    CHECK(fasticc::RecommendCollageGridDimensions(2u) == std::make_pair(2, 2));
    CHECK(fasticc::RecommendCollageGridDimensions(4u) == std::make_pair(2, 2));
    CHECK(fasticc::RecommendCollageGridDimensions(5u) == std::make_pair(3, 3));
    CHECK(fasticc::RecommendCollageGridDimensions(9u) == std::make_pair(3, 3));
    CHECK(fasticc::RecommendCollageGridDimensions(10u) == std::make_pair(4, 4));
    CHECK(fasticc::RecommendCollageGridDimensions(16u) == std::make_pair(4, 4));
}

void TestGridLayoutWithSolidFillSlots() {
    std::vector<fasticc::CollageSourceItem> items;
    for (std::uint64_t i = 1; i <= 5; ++i) {
        items.push_back(MakeItem(i, 1000u, 1000u));
    }
    fasticc::CollageStyleOptions style;
    style.kind = fasticc::CollageLayoutKind::Grid;
    style.gridAutoDimensions = true;
    style.gridSquareCells = true;
    style.gapPx = 10;
    style.paddingPx = 10;

    const auto layout = fasticc::BuildGridCollageLayout(items, style);
    CHECK(layout.effectiveRows == 3);
    CHECK(layout.effectiveCols == 3);
    CHECK(layout.cells.size() == 9u);
    VerifyAllPlacedNoOverlap(layout, 5u);

    std::size_t emptySlots = 0u;
    const int expectedW = layout.cells[0].destRect.Width();
    const int expectedH = layout.cells[0].destRect.Height();
    for (const auto& cell : layout.cells) {
        CHECK(std::abs(cell.destRect.Width() - expectedW) <= 1);
        CHECK(std::abs(cell.destRect.Height() - expectedH) <= 1);
        if (cell.itemIndex < 0) ++emptySlots;
    }
    CHECK(emptySlots == 4u);
}

void TestLongAndWideLayouts() {
    std::vector<fasticc::CollageSourceItem> items = {
        MakeItem(1u, 1200u, 800u),
        MakeItem(2u, 900u, 1600u),
        MakeItem(3u, 1000u, 1000u),
    };
    fasticc::CollageStyleOptions style;
    style.gapPx = 12;
    style.paddingPx = 12;

    style.kind = fasticc::CollageLayoutKind::LongImage;
    const auto longLayout = fasticc::BuildLongImageLayout(items, style);
    VerifyAllPlacedNoOverlap(longLayout, 3u);
    CHECK(longLayout.canvasHeight > longLayout.canvasWidth);
    CHECK(static_cast<std::uint64_t>(longLayout.canvasWidth) * longLayout.canvasHeight <= 30000000ull);
    CHECK(longLayout.canvasWidth == 1200 + 24);
    for (std::size_t i = 0; i < longLayout.cells.size(); ++i) {
        CHECK(longLayout.cells[i].cropLoss <= 0.02f);
        if (i + 1u < longLayout.cells.size()) {
            CHECK(longLayout.cells[i + 1u].destRect.top - longLayout.cells[i].destRect.bottom == 12);
        }
    }

    style.kind = fasticc::CollageLayoutKind::WideImage;
    const auto wideLayout = fasticc::BuildWideImageLayout(items, style);
    VerifyAllPlacedNoOverlap(wideLayout, 3u);
    CHECK(wideLayout.canvasWidth > wideLayout.canvasHeight);
    CHECK(static_cast<std::uint64_t>(wideLayout.canvasWidth) * wideLayout.canvasHeight <= 30000000ull);
    CHECK(wideLayout.canvasHeight == 1600 + 24);
    for (std::size_t i = 0; i < wideLayout.cells.size(); ++i) {
        CHECK(wideLayout.cells[i].cropLoss <= 0.02f);
        if (i + 1u < wideLayout.cells.size()) {
            CHECK(wideLayout.cells[i + 1u].destRect.left - wideLayout.cells[i].destRect.right == 12);
        }
    }
}

void TestOutputSizeLockAnd30MpBudget() {
    // Huge inputs must stay strictly within 30 MP across every mode.
    std::vector<fasticc::CollageSourceItem> huge;
    for (std::uint64_t i = 1; i <= 8; ++i) {
        huge.push_back(MakeItem(i, 4000u, 3000u));
    }
    fasticc::CollageStyleOptions style;
    style.gapPx = 12;
    style.paddingPx = 12;
    for (auto kind : {
            fasticc::CollageLayoutKind::LongImage,
            fasticc::CollageLayoutKind::WideImage,
            fasticc::CollageLayoutKind::Grid,
            fasticc::CollageLayoutKind::Smart}) {
        style.kind = kind;
        fasticc::CollageSession session;
        session.Reset(huge, kind);
        const auto& layout = session.CurrentLayout();
        CHECK(layout.Valid());
        const std::uint64_t px = static_cast<std::uint64_t>(layout.canvasWidth) *
            static_cast<std::uint64_t>(layout.canvasHeight);
        CHECK(px > 0ull && px <= fasticc::kCollageMaxOutputPixels);
    }

    // LongImage adapts width to the widest image; WideImage adapts height to the tallest image.
    std::vector<fasticc::CollageSourceItem> varied = {
        MakeItem(1u, 800u, 1200u),
        MakeItem(2u, 2000u, 1000u),
        MakeItem(3u, 1200u, 2400u),
    };
    fasticc::CollageSession longSession;
    longSession.Reset(varied, fasticc::CollageLayoutKind::LongImage);
    CHECK(longSession.CurrentLayout().canvasWidth == 2000 + 24);

    fasticc::CollageSession wideSession;
    wideSession.Reset(varied, fasticc::CollageLayoutKind::WideImage);
    CHECK(wideSession.CurrentLayout().canvasHeight == 2400 + 24);

    // Manual Width computes Height proportionally; manual Height computes Width proportionally;
    // oversized request clamps <= 30 MP and preserves aspect.
    const double natAspect = static_cast<double>(longSession.CurrentLayout().canvasWidth) /
        static_cast<double>(longSession.CurrentLayout().canvasHeight);
    CHECK(longSession.SetTargetOutputWidth(1000));
    CHECK(longSession.CurrentLayout().canvasWidth == 1000);
    CHECK(std::abs(longSession.CurrentLayout().canvasHeight -
        static_cast<int>(std::lround(1000.0 / natAspect))) <= 2);

    CHECK(longSession.SetTargetOutputHeight(3000));
    CHECK(longSession.CurrentLayout().canvasHeight == 3000);
    CHECK(std::abs(longSession.CurrentLayout().canvasWidth -
        static_cast<int>(std::lround(3000.0 * natAspect))) <= 2);

    CHECK(longSession.SetTargetOutputWidth(16000));
    const std::uint64_t clampedPx = static_cast<std::uint64_t>(longSession.CurrentLayout().canvasWidth) *
        static_cast<std::uint64_t>(longSession.CurrentLayout().canvasHeight);
    CHECK(clampedPx <= fasticc::kCollageMaxOutputPixels);
    CHECK(longSession.CurrentLayout().canvasWidth < 16000);

    CHECK(longSession.ResetOutputSizeAuto());
    CHECK(longSession.CurrentLayout().canvasWidth == 2000 + 24);
}

void TestSmartCandidatesAndHeroSpan() {
    // 2 tall portraits + 3 squares: aspect-aware Smart mode should place them with low crop loss.
    std::vector<fasticc::CollageSourceItem> mixed = {
        MakeItem(1u, 900u, 1600u),
        MakeItem(2u, 900u, 1600u),
        MakeItem(3u, 1000u, 1000u),
        MakeItem(4u, 1000u, 1000u),
        MakeItem(5u, 1000u, 1000u),
    };
    fasticc::CollageStyleOptions style;
    style.kind = fasticc::CollageLayoutKind::Smart;
    style.smartAllowReorder = true;
    style.gapPx = 12;
    style.paddingPx = 12;

    const auto candidates = fasticc::BuildSmartCollageCandidates(mixed, style);
    CHECK(!candidates.empty());
    VerifyAllPlacedNoOverlap(candidates.front(), mixed.size());
    CHECK(candidates.front().maxCropLoss < 0.25f);

    // 1 wide hero + 2 tall + 2 square: candidate pool should include a hero-span layout
    // where the wide image spans full content width across sub-columns below.
    std::vector<fasticc::CollageSourceItem> heroSet = {
        MakeItem(10u, 1600u, 900u),
        MakeItem(11u, 800u, 1200u),
        MakeItem(12u, 800u, 1200u),
        MakeItem(13u, 1000u, 1000u),
        MakeItem(14u, 1000u, 1000u),
    };
    const auto heroCandidates = fasticc::BuildSmartCollageCandidates(heroSet, style);
    CHECK(!heroCandidates.empty());
    bool foundFullWidthHero = false;
    for (const auto& cand : heroCandidates) {
        VerifyAllPlacedNoOverlap(cand, heroSet.size());
        const int contentW = cand.canvasWidth - 2 * style.paddingPx;
        for (const auto& cell : cand.cells) {
            if (cell.itemIndex == 0 && cell.destRect.Width() >= contentW - 2) {
                foundFullWidthHero = true;
            }
        }
    }
    CHECK(foundFullWidthHero);

    // Disabling reorder must preserve order in slice tree traversal without reordering item indices randomly.
    style.smartAllowReorder = false;
    const auto ordered = fasticc::BuildSmartCollageCandidates(heroSet, style);
    CHECK(!ordered.empty());
    VerifyAllPlacedNoOverlap(ordered.front(), heroSet.size());
}

void TestCollageSessionEditingAndUndo() {
    std::vector<fasticc::CollageSourceItem> items = {
        MakeItem(1u, 900u, 1600u),
        MakeItem(2u, 1000u, 1000u),
        MakeItem(3u, 1600u, 900u),
        MakeItem(4u, 1000u, 1000u),
        MakeItem(5u, 1000u, 1200u),
    };
    fasticc::CollageSession session;
    session.Reset(items, fasticc::CollageLayoutKind::Smart);
    CHECK(session.ItemCount() == 5u);
    CHECK(session.CurrentLayout().Valid());
    CHECK(session.Style().backgroundKind == fasticc::CollageBackgroundKind::White);
    CHECK(fasticc::ResolveCollageBackgroundColor(session.Style()) ==
        (fasticc::CollageColor{255u, 255u, 255u, 255u}));

    const auto firstId = session.Items()[0].id;
    const auto secondId = session.Items()[1].id;
    CHECK(session.SwapItems(0u, 1u));
    CHECK(session.Items()[0].id == secondId);
    CHECK(session.Items()[1].id == firstId);
    CHECK(session.CanUndo());
    CHECK(session.Undo());
    CHECK(session.Items()[0].id == firstId);

    if (session.SmartVariantCount() > 1u) {
        const auto prevIdx = session.ActiveSmartVariantIndex();
        CHECK(session.CycleSmartVariant());
        CHECK(session.ActiveSmartVariantIndex() != prevIdx);
        CHECK(session.Undo());
        CHECK(session.ActiveSmartVariantIndex() == prevIdx);
    }

    const auto& dividers = session.CurrentLayout().dividers;
    if (!dividers.empty()) {
        const auto& div = dividers.front();
        CHECK(session.CommitDividerDrag(div.nodePath, div.splitIndex, 0.5f, 0.5f, 0.65f, 0.35f));
        CHECK(session.CanUndo());
        CHECK(session.Undo());
    }

    CHECK(session.CommitItemPan(0u, 0.5f, 0.5f, 0.25f, 0.75f));
    CHECK(std::abs(session.Items()[0].panU - 0.25f) < 0.001f);
    CHECK(std::abs(session.Items()[0].panV - 0.75f) < 0.001f);
    CHECK(session.Undo());
    CHECK(std::abs(session.Items()[0].panU - 0.5f) < 0.001f);

    CHECK(session.RemoveItem(4u));
    CHECK(session.ItemCount() == 4u);
    CHECK(session.Undo());
    CHECK(session.ItemCount() == 5u);
}

void TestCompositeCanvasColorsAndEmptySlots() {
    std::vector<fasticc::CollageSourceItem> items = {
        MakeItem(1u, 100u, 100u),
        MakeItem(2u, 100u, 100u),
    };
    fasticc::CollageStyleOptions style;
    style.kind = fasticc::CollageLayoutKind::Grid;
    style.gridAutoDimensions = false;
    style.gridRows = 2;
    style.gridCols = 2;
    style.gridSquareCells = true;
    style.gapPx = 8;
    style.paddingPx = 8;
    style.backgroundKind = fasticc::CollageBackgroundKind::Custom;
    style.customBackground = fasticc::CollageColor{10u, 20u, 30u, 255u};

    const auto layout = fasticc::BuildGridCollageLayout(items, style);
    CHECK(layout.cells.size() == 4u);

    std::vector<std::uint8_t> red(100u * 100u * 4u);
    std::vector<std::uint8_t> green(100u * 100u * 4u);
    for (std::size_t p = 0; p < 100u * 100u; ++p) {
        red[p * 4u + 0u] = 0u;   red[p * 4u + 1u] = 0u;   red[p * 4u + 2u] = 255u; red[p * 4u + 3u] = 255u;
        green[p * 4u + 0u] = 0u; green[p * 4u + 1u] = 255u; green[p * 4u + 2u] = 0u; green[p * 4u + 3u] = 255u;
    }
    std::vector<fasticc::CollageDecodedSourceView> views = {
        {100u, 100u, 400u, red.data()},
        {100u, 100u, 400u, green.data()},
    };
    std::vector<std::uint8_t> out;
    CHECK(fasticc::CompositeCollageCanvas(layout, style, views, out));
    CHECK(out.size() == static_cast<std::size_t>(layout.canvasWidth) * layout.canvasHeight * 4u);

    // Top-left padding pixel should equal custom background (B=30, G=20, R=10, A=255).
    CHECK(out[0] == 30u && out[1] == 20u && out[2] == 10u && out[3] == 255u);

    // Center of cell 0 (item 0 = red).
    const auto& c0 = layout.cells[0].destRect;
    const std::size_t c0x = static_cast<std::size_t>((c0.left + c0.right) / 2);
    const std::size_t c0y = static_cast<std::size_t>((c0.top + c0.bottom) / 2);
    const std::size_t c0Off = (c0y * static_cast<std::size_t>(layout.canvasWidth) + c0x) * 4u;
    CHECK(out[c0Off + 2u] == 255u && out[c0Off + 0u] == 0u);

    // Center of cell 3 (empty slot -> solid background fill).
    const auto& c3 = layout.cells[3].destRect;
    const std::size_t c3x = static_cast<std::size_t>((c3.left + c3.right) / 2);
    const std::size_t c3y = static_cast<std::size_t>((c3.top + c3.bottom) / 2);
    const std::size_t c3Off = (c3y * static_cast<std::size_t>(layout.canvasWidth) + c3x) * 4u;
    CHECK(out[c3Off + 0u] == 30u && out[c3Off + 1u] == 20u && out[c3Off + 2u] == 10u && out[c3Off + 3u] == 255u);
}

}  // namespace

int main() {
    TestGridRecommendation();
    TestGridLayoutWithSolidFillSlots();
    TestLongAndWideLayouts();
    TestOutputSizeLockAnd30MpBudget();
    TestSmartCandidatesAndHeroSpan();
    TestCollageSessionEditingAndUndo();
    TestCompositeCanvasColorsAndEmptySlots();
    if (gFailures != 0) {
        std::cerr << gFailures << " check(s) failed\n";
        return 1;
    }
    return 0;
}
