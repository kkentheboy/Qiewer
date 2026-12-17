#include "../../src/context_popup_layout.h"

#include <cstdio>
#include <vector>

namespace {

int g_failures = 0;

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            std::fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__); \
            ++g_failures; \
        } \
    } while (false)

void TestNormalMarginsSeparatorsAndRects() {
    const auto layout = fasticc::BuildContextPopupLayout(225, 96u, false, {false, true, false});
    CHECK(layout.margin == 4);
    CHECK(layout.contentHeight == 75);
    CHECK(layout.itemRects.size() == 3u);
    CHECK(layout.itemRects[0].left == 2 && layout.itemRects[0].top == 2);
    CHECK(layout.itemRects[0].right == 223 && layout.itemRects[0].bottom == 35);
    CHECK(layout.itemRects[1].top == 31 && layout.itemRects[1].bottom == 44);
    CHECK(layout.itemRects[2].top == 40 && layout.itemRects[2].bottom == 73);
}

void TestHitBoundariesAndSeparators() {
    const auto layout = fasticc::BuildContextPopupLayout(225, 96u, false, {false, true, false});
    CHECK(fasticc::HitTestContextPopupItem(layout, {0, 0}) == -1);
    CHECK(fasticc::HitTestContextPopupItem(layout, {0, 4}) == 0);
    CHECK(fasticc::HitTestContextPopupItem(layout, {224, 32}) == 0);
    CHECK(fasticc::HitTestContextPopupItem(layout, {10, 33}) == -1);
    CHECK(fasticc::HitTestContextPopupItem(layout, {10, 41}) == -1);
    CHECK(fasticc::HitTestContextPopupItem(layout, {10, 42}) == 2);
    CHECK(fasticc::HitTestContextPopupItem(layout, {225, 42}) == -1);
    CHECK(fasticc::HitTestContextPopupItem(layout, {10, 71}) == -1);
    CHECK(fasticc::HitTestContextPopupItem(layout, {10, 75}) == -1);
}

void TestSpaciousDpiGeometry() {
    const auto layout = fasticc::BuildContextPopupLayout(300, 144u, true, {false, true});
    CHECK(layout.margin == 12);
    CHECK(layout.contentHeight == 99);
    CHECK(layout.itemRects[0].left == 10 && layout.itemRects[0].right == 290);
    CHECK(layout.itemRects[0].top == 10 && layout.itemRects[0].bottom == 71);
    CHECK(layout.itemRects[1].top == 67 && layout.itemRects[1].bottom == 89);
    CHECK(fasticc::HitTestContextPopupItem(layout, {5, 12}) == 0);
    CHECK(fasticc::HitTestContextPopupItem(layout, {5, 69}) == -1);

    const auto clamped = fasticc::BuildContextPopupLayout(225, 0u, false, {false});
    CHECK(clamped.margin == 4);
    CHECK(clamped.contentHeight == 37);
}

void TestPaintRowsMatchHitBands() {
    for (const auto dpi : {96u, 120u, 144u, 168u, 192u}) {
        for (const bool spacious : {false, true}) {
            const auto layout = fasticc::BuildContextPopupLayout(400, dpi, spacious,
                {false, true, false, false});
            int top = layout.margin;
            for (std::size_t i = 0; i < layout.itemRects.size(); ++i) {
                const auto row = fasticc::ContextPopupRowRect(layout, i);
                CHECK(row.left == layout.margin && row.right == 400 - layout.margin);
                CHECK(row.top == top && row.bottom > row.top);
                const int expected = layout.separators[i] ? -1 : static_cast<int>(i);
                CHECK(fasticc::HitTestContextPopupItem(layout, {row.left, row.top}) == expected);
                CHECK(fasticc::HitTestContextPopupItem(layout, {row.right - 1, row.bottom - 1}) == expected);
                top = row.bottom;
            }
            CHECK(top + layout.margin == layout.contentHeight);
            const auto invalid = fasticc::ContextPopupRowRect(layout, layout.itemRects.size());
            CHECK(invalid.left == 0 && invalid.right == 0 && invalid.top == 0 && invalid.bottom == 0);
        }
    }
}

void TestScrollAndKeyboardReveal() {
    const auto layout = fasticc::BuildContextPopupLayout(225, 96u, false,
        {false, true, false, false, false});
    CHECK(fasticc::ClampContextPopupScroll(layout.contentHeight, 60, -12) == 0);
    CHECK(fasticc::ClampContextPopupScroll(layout.contentHeight, 60, 999) == layout.contentHeight - 60);
    CHECK(fasticc::ClampContextPopupScroll(layout.contentHeight, 500, 50) == 0);
    const int last = fasticc::RevealContextPopupItem(layout, 4, 60, 0);
    CHECK(last > 0);
    CHECK(layout.itemRects[4].bottom - 2 - last <= 60);
    CHECK(fasticc::HitTestContextPopupItem(layout, {10, last + 59}) == 4);
    const int first = fasticc::RevealContextPopupItem(layout, 0, 60, last);
    CHECK(first <= layout.itemRects[0].top + 2);
    CHECK(fasticc::RevealContextPopupItem(layout, -1, 60, first) == first);
}

}  // namespace

int main() {
    TestNormalMarginsSeparatorsAndRects();
    TestHitBoundariesAndSeparators();
    TestSpaciousDpiGeometry();
    TestPaintRowsMatchHitBands();
    TestScrollAndKeyboardReveal();
    return g_failures == 0 ? 0 : 1;
}
