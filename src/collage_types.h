#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace fasticc {

enum class CollageLayoutKind : std::uint8_t {
    Smart,
    Grid,
    LongImage,
    WideImage
};

enum class CollageBackgroundKind : std::uint8_t {
    White,
    Black,
    Transparent,
    Custom
};

enum class CollageCellFitMode : std::uint8_t {
    Cover,
    Contain
};

enum class CollageOutputSizeLock : std::uint8_t {
    Auto,
    Width,
    Height
};

struct CollageRect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    int Width() const noexcept { return std::max(0, right - left); }
    int Height() const noexcept { return std::max(0, bottom - top); }
    bool Empty() const noexcept { return Width() <= 0 || Height() <= 0; }
};

struct CollageRectF {
    float left = 0.0f;
    float top = 0.0f;
    float right = 1.0f;
    float bottom = 1.0f;

    float Width() const noexcept { return std::max(0.0f, right - left); }
    float Height() const noexcept { return std::max(0.0f, bottom - top); }
};

struct CollageColor {
    std::uint8_t r = 255u;
    std::uint8_t g = 255u;
    std::uint8_t b = 255u;
    std::uint8_t a = 255u;

    bool operator==(const CollageColor& other) const noexcept {
        return r == other.r && g == other.g && b == other.b && a == other.a;
    }
    bool operator!=(const CollageColor& other) const noexcept {
        return !(*this == other);
    }
};

struct CollageSourceItem {
    std::uint64_t id = 0u;
    std::wstring path;
    std::wstring displayName;
    bool isClipboard = false;
    std::shared_ptr<const std::vector<std::uint8_t>> clipboardEncodedBytes;
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    bool dimensionsReady = false;
    bool loadFailed = false;
    float panU = 0.5f;
    float panV = 0.5f;

    float AspectRatio() const noexcept {
        const std::uint32_t w = width > 0u ? width : 1000u;
        const std::uint32_t h = height > 0u ? height : 1000u;
        return static_cast<float>(w) / static_cast<float>(h);
    }
};

enum class CollageSliceSplitAxis : std::uint8_t {
    None,
    // Children stacked top-to-bottom sharing the same width (one column).
    HorizontalStack,
    // Children placed left-to-right sharing the same height (one row).
    VerticalStack
};

struct CollageSliceNode {
    CollageSliceSplitAxis axis = CollageSliceSplitAxis::None;
    int itemIndex = -1;
    std::vector<CollageSliceNode> children;
    std::vector<float> weights;

    static CollageSliceNode Leaf(int index) {
        CollageSliceNode node;
        node.axis = CollageSliceSplitAxis::None;
        node.itemIndex = index;
        return node;
    }
};

struct CollageDividerHandle {
    std::vector<std::size_t> nodePath;
    std::size_t splitIndex = 0u;
    bool verticalLine = false;
    CollageRect bounds{};
    CollageRect parentBounds{};
};

struct CollageCellPlacement {
    int itemIndex = -1;
    CollageRect destRect{};
    CollageRectF srcCropNorm{0.0f, 0.0f, 1.0f, 1.0f};
    float cropLoss = 0.0f;
};

struct CollageStyleOptions {
    CollageLayoutKind kind = CollageLayoutKind::Smart;
    int gridRows = 0;
    int gridCols = 0;
    bool gridAutoDimensions = true;
    bool gridSquareCells = true;
    CollageCellFitMode gridFitMode = CollageCellFitMode::Cover;
    bool smartAllowReorder = true;
    int gapPx = 12;
    int paddingPx = 12;
    CollageBackgroundKind backgroundKind = CollageBackgroundKind::White;
    CollageColor customBackground{255u, 255u, 255u, 255u};
    CollageOutputSizeLock outputSizeLock = CollageOutputSizeLock::Auto;
    int targetOutputWidth = 0;
    int targetOutputHeight = 0;
    std::uint32_t maxOutputEdge = 16384u;
};

struct CollageLayoutResult {
    int canvasWidth = 0;
    int canvasHeight = 0;
    int effectiveRows = 0;
    int effectiveCols = 0;
    std::wstring variantLabel;
    float score = 0.0f;
    float maxCropLoss = 0.0f;
    CollageSliceNode root{};
    std::vector<CollageCellPlacement> cells;
    std::vector<CollageDividerHandle> dividers;

    bool Valid() const noexcept {
        return canvasWidth > 0 && canvasHeight > 0 && !cells.empty();
    }
};

struct CollageDecodedSourceView {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::uint32_t stride = 0u;
    const std::uint8_t* bgra = nullptr;

    bool Valid() const noexcept {
        return width > 0u && height > 0u && stride >= width * 4u && bgra != nullptr;
    }
};

}  // namespace fasticc
