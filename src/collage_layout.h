#pragma once

#include "collage_types.h"

#include <cstddef>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace fasticc {

constexpr int kCollageMaxGridAxis = 8;
constexpr int kCollageMaxGapPx = 120;
constexpr int kCollageMaxPaddingPx = 160;
constexpr std::uint32_t kCollageMinOutputEdge = 512u;
constexpr std::uint32_t kCollageMaxOutputEdge = 16384u;
constexpr std::uint64_t kCollageMaxOutputPixels = 30000000ull;

void ClampCollageCanvasTo30Mp(
    int& width,
    int& height,
    std::uint32_t maxEdge = kCollageMaxOutputEdge) noexcept;

void ResolveCollageCanvasDimensions(
    int naturalWidth,
    int naturalHeight,
    const CollageStyleOptions& style,
    int& outWidth,
    int& outHeight,
    bool* outClampedByBudget = nullptr) noexcept;

// Smart square grid recommendation: 1->1x1, 2..4->2x2, 5..9->3x3, 10..16->4x4, etc.
std::pair<int, int> RecommendCollageGridDimensions(std::size_t itemCount) noexcept;

CollageColor ResolveCollageBackgroundColor(const CollageStyleOptions& style) noexcept;

CollageRectF ComputeCoverCropRect(
    float sourceAspect,
    float slotAspect,
    float panU,
    float panV,
    float* outCropLoss = nullptr) noexcept;

CollageLayoutResult BuildLongImageLayout(
    const std::vector<CollageSourceItem>& items,
    const CollageStyleOptions& style);

CollageLayoutResult BuildWideImageLayout(
    const std::vector<CollageSourceItem>& items,
    const CollageStyleOptions& style);

CollageLayoutResult BuildGridCollageLayout(
    const std::vector<CollageSourceItem>& items,
    const CollageStyleOptions& style);

CollageLayoutResult ResolveSliceTreeLayout(
    const CollageSliceNode& root,
    const std::vector<CollageSourceItem>& items,
    const CollageStyleOptions& style,
    const std::wstring& variantLabel,
    float explicitCanvasAspect = 0.0f);

std::vector<CollageLayoutResult> BuildSmartCollageCandidates(
    const std::vector<CollageSourceItem>& items,
    const CollageStyleOptions& style);

// Pure CPU premultiplied-BGRA compositor used by tests and fallback export.
bool CompositeCollageCanvas(
    const CollageLayoutResult& layout,
    const CollageStyleOptions& style,
    const std::vector<CollageDecodedSourceView>& sources,
    std::vector<std::uint8_t>& outBgra,
    const std::function<bool()>& cancelled = {});

}  // namespace fasticc
