#include "thumbnail_badge.h"
#include "thumbnail_badge_policy.h"

#include <algorithm>
#include <array>
#include <cassert>

int main() {
    using namespace fasticc::thumbnail_badge_policy;
    assert(BakedBadgeLabelForExtension(L"camera.ARW") == L"ARW");
    assert(BakedBadgeLabelForFormatLabel(L"nef") == L"NEF");
    assert(BakedBadgeLabelForFormatLabel(L"PNG").empty());
    assert(BakedBadgeLabelForExtension(L"image.psd").empty());
    assert(BakedBadgeLabelForExtension(L"image.psb").empty());
    assert(BakedBadgeLabelForFormatLabel(L"AI").empty());
    for (const auto& format : qiewer::preview::detail::kFormats)
        if (qiewer::preview::HasFormatFeature(format.features, qiewer::preview::FormatFeature::Raw))
            assert(!BakedBadgeLabelForExtension(format.extension).empty());
    assert(fasticc::thumbnail_badge::CalculateBadgeFontHeight(256, 256) == 23);
    assert(fasticc::thumbnail_badge::CalculateBadgeFontHeight(320, 180) == 29);
    assert(fasticc::thumbnail_badge::CalculateBadgeFontHeight(180, 320) == 29);
    assert(fasticc::thumbnail_badge::CalculateBadgeFontHeight(1024, 100) == 25);
    assert(fasticc::thumbnail_badge::CalculateBadgeFontHeight(100, 1024) == 25);
    assert(fasticc::thumbnail_badge::CalculateBadgeFontHeight(512, 64) == 16);
    assert(fasticc::thumbnail_badge::CalculateBadgeFontHeight(64, 512) == 16);
    assert(fasticc::thumbnail_badge::CalculateBadgeFontHeight(8, 512) == 8);

    constexpr std::array<std::pair<int, int>, 7> sizes{{
        {256, 256}, {320, 180}, {180, 320}, {1024, 100},
        {100, 1024}, {512, 64}, {64, 512}}};
    for (const auto [width, height] : sizes) {
        const int shortEdge = std::min(width, height);
        const int font = fasticc::thumbnail_badge::CalculateBadgeFontHeight(width, height);
        assert(font > 0);
        assert(font <= shortEdge);
        const auto layout = fasticc::thumbnail_badge::CalculateBadgeLayout(
            width, height, font * 2, font, font);
        assert(layout.IsValid());
        assert(layout.left >= 0 && layout.top >= 0);
        assert(layout.right <= width && layout.bottom <= height);
        assert(layout.right > layout.left && layout.bottom > layout.top);
        assert(layout.cornerRadius > 0);
        if (width != height) {
            assert((layout.bottom - layout.top) < shortEdge);
        }
    }
    return 0;
}
