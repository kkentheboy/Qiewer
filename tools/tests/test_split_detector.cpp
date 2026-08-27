#include "split_detector.h"
#include "split_session.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {
using namespace fasticc;

struct Image {
    int width;
    int height;
    std::vector<std::uint8_t> pixels;

    Image(int w, int h) : width(w), height(h), pixels(static_cast<std::size_t>(w) * h * 4u, 255u) {}

    void set(int x, int y, int b, int g, int r) {
        const auto offset = (static_cast<std::size_t>(y) * width + x) * 4u;
        pixels[offset + 0] = static_cast<std::uint8_t>(std::clamp(b, 0, 255));
        pixels[offset + 1] = static_cast<std::uint8_t>(std::clamp(g, 0, 255));
        pixels[offset + 2] = static_cast<std::uint8_t>(std::clamp(r, 0, 255));
        pixels[offset + 3] = 255u;
    }

    void fillGray(int left, int top, int right, int bottom, int value) {
        for (int y = top; y < bottom; ++y) {
            for (int x = left; x < right; ++x) set(x, y, value, value, value);
        }
    }

    void textured(int left, int top, int right, int bottom, int base) {
        for (int y = top; y < bottom; ++y) {
            for (int x = left; x < right; ++x) {
                const int delta = ((x * 17 + y * 13) % 31) - 15;
                set(x, y, base + delta, base + delta / 2, base - delta / 3);
            }
        }
    }

    SplitImageView view() const {
        return {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height),
                static_cast<std::uint32_t>(width * 4), pixels.data()};
    }
};

bool CheckApproximateSeparatorRefinement() {
    Image image(320, 500);
    image.textured(0, 0, 320, 246, 75);
    image.fillGray(0, 246, 320, 254, 250);
    image.textured(0, 254, 320, 500, 145);

    for (int anchor : {238, 242, 246, 250, 254, 258, 262}) {
        const std::vector<SplitBoundary> approximate{{
            SplitOrientation::Horizontal, SplitBoundaryType::DirectCut, anchor, anchor}};
        const auto resolved = ResolveLongExportBoundaries(image.view(), approximate);
        const SplitBoundary* interior = nullptr;
        for (const auto& boundary : resolved) {
            if (boundary.orientation == SplitOrientation::Horizontal && boundary.start > 0 &&
                boundary.end < image.height) {
                interior = &boundary;
                break;
            }
        }
        if (!interior || interior->type != SplitBoundaryType::SeparatorBand ||
            interior->start > 248 || interior->end < 252 ||
            std::abs(interior->Center() - 250) > 7) {
            std::cerr << "separator refinement failed at anchor " << anchor << '\n';
            return false;
        }
        const auto rects = BuildSplitRects(image.width, image.height, resolved, 1);
        if (rects.size() != 2u || rects[0].left != 1 || rects[0].right != image.width - 1 ||
            rects[0].top != 1 || rects[1].left != 1 || rects[1].right != image.width - 1 ||
            rects[1].bottom != image.height - 1 || rects[0].bottom >= rects[1].top) {
            std::cerr << "1px safe-inset geometry failed at anchor " << anchor << '\n';
            return false;
        }
    }

    // A local refinement window must never jump to a stronger seam far away.
    const std::vector<SplitBoundary> far{{
        SplitOrientation::Horizontal, SplitBoundaryType::DirectCut, 100, 100}};
    const auto resolvedFar = ResolveLongExportBoundaries(image.view(), far);
    for (const auto& boundary : resolvedFar) {
        if (boundary.orientation == SplitOrientation::Horizontal && boundary.start > 0 &&
            boundary.end < image.height) {
            if (std::abs(boundary.Center() - 100) > 48) {
                std::cerr << "local refinement jumped to a distant seam\n";
                return false;
            }
            return true;
        }
    }
    std::cerr << "far-anchor refinement produced no interior boundary\n";
    return false;
}

void FillTexturedContent(Image& image, int left, int top, int right, int bottom) {
    for (int y = top; y < bottom; ++y) {
        for (int x = left; x < right; ++x) {
            const int delta = ((x * 19 + y * 11) % 47) - 23;
            image.set(x, y, 80 + delta, 120 - delta / 2, 165 + delta / 3);
        }
    }
}

bool CheckOuterMarginSafety() {
    // True white frame: detect it and retain the additional 1px safe inset.
    Image white(200, 160);
    FillTexturedContent(white, 12, 12, 188, 148);
    const auto whiteBoundaries = ResolveLongExportBoundaries(white.view(), {});
    const auto whiteRects = BuildSplitRects(white.width, white.height, whiteBoundaries, 1);
    if (whiteBoundaries.size() != 4u || whiteRects.size() != 1u ||
        whiteRects[0].left < 13 || whiteRects[0].top < 13 ||
        whiteRects[0].right > 187 || whiteRects[0].bottom > 147) {
        std::cerr << "white outer margin detection failed\n";
        return false;
    }

    // A same-color frame also qualifies when both corners on that side agree.
    Image colored(200, 160);
    for (int y = 0; y < colored.height; ++y) {
        for (int x = 0; x < colored.width; ++x) colored.set(x, y, 40, 80, 120);
    }
    FillTexturedContent(colored, 10, 10, 190, 150);
    if (ResolveLongExportBoundaries(colored.view(), {}).size() != 4u) {
        std::cerr << "colored outer margin detection failed\n";
        return false;
    }

    // Real content touching the edge must not be cropped because a corner color repeats.
    Image noFrame(200, 160);
    FillTexturedContent(noFrame, 0, 0, 200, 160);
    if (!ResolveLongExportBoundaries(noFrame.view(), {}).empty()) {
        std::cerr << "textured content acquired false outer margins\n";
        return false;
    }

    // Regression: flat/low-texture content previously looked like a giant border and could
    // lose roughly 45% of the image. It must remain intact unless a transition is observed.
    Image flat(200, 160);
    for (int y = 0; y < flat.height; ++y) {
        for (int x = 0; x < flat.width; ++x) {
            const int base = y < 80 ? 70 : 145;
            const int delta = ((x * 7 + y * 3) % 13) - 6;
            flat.set(x, y, base + delta, base + delta, base + delta);
        }
    }
    if (!ResolveLongExportBoundaries(flat.view(), {}).empty()) {
        std::cerr << "flat content acquired false outer margins\n";
        return false;
    }
    return true;
}
}  // namespace

int main() {
    if (!CheckApproximateSeparatorRefinement() || !CheckOuterMarginSafety()) return 1;
    std::cout << "split detector export regression tests passed\n";
    return 0;
}
