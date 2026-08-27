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

}  // namespace

int main() {
    TestNormalMarginsSeparatorsAndRects();
    TestHitBoundariesAndSeparators();
    TestSpaciousDpiGeometry();
    return g_failures == 0 ? 0 : 1;
}
