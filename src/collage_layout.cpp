#include "collage_layout.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace fasticc {
namespace {

constexpr float kMinAspect = 0.25f;
constexpr float kMaxAspect = 4.0f;

float ClampAspect(float aspect) noexcept {
    if (!std::isfinite(aspect) || aspect <= 0.0f) return 1.0f;
    return std::clamp(aspect, kMinAspect, kMaxAspect);
}

float ItemAspect(const std::vector<CollageSourceItem>& items, int index) noexcept {
    if (index < 0 || static_cast<std::size_t>(index) >= items.size()) return 1.0f;
    return ClampAspect(items[static_cast<std::size_t>(index)].AspectRatio());
}

int ClampGap(const CollageStyleOptions& style) noexcept {
    return std::clamp(style.gapPx, 0, kCollageMaxGapPx);
}

int ClampPadding(const CollageStyleOptions& style) noexcept {
    return std::clamp(style.paddingPx, 0, kCollageMaxPaddingPx);
}

float MedianFloat(std::vector<float> values, float fallback = 1.0f) {
    if (values.empty()) return fallback;
    std::sort(values.begin(), values.end());
    const std::size_t mid = values.size() / 2u;
    if (values.size() % 2u == 1u) return values[mid];
    return 0.5f * (values[mid - 1u] + values[mid]);
}

std::uint32_t ComputeMaxDimension(
    const std::vector<CollageSourceItem>& items,
    bool horizontal) noexcept {
    std::uint32_t best = 0u;
    for (const auto& item : items) {
        const std::uint32_t d = horizontal ? item.width : item.height;
        if (d > best) best = d;
    }
    if (best == 0u) return 1600u;
    return std::clamp(best, 64u, kCollageMaxOutputEdge);
}

std::uint32_t ComputeReferenceDimension(
    const std::vector<CollageSourceItem>& items,
    bool horizontal) {
    std::vector<std::uint32_t> dims;
    dims.reserve(items.size());
    for (const auto& item : items) {
        const std::uint32_t d = horizontal ? item.width : item.height;
        if (d > 0u) dims.push_back(d);
    }
    if (dims.empty()) return 1600u;
    std::sort(dims.begin(), dims.end());
    const std::size_t pick = (dims.size() * 3u) / 4u;
    return std::clamp(dims[std::min(pick, dims.size() - 1u)], 320u, 4096u);
}

}  // namespace

void ClampCollageCanvasTo30Mp(int& width, int& height, std::uint32_t maxEdge) noexcept {
    width = std::max(1, width);
    height = std::max(1, height);
    const double edgeLimit = static_cast<double>(std::clamp(maxEdge, kCollageMinOutputEdge, kCollageMaxOutputEdge));
    double scale = 1.0;
    if (static_cast<double>(width) > edgeLimit) {
        scale = std::min(scale, edgeLimit / static_cast<double>(width));
    }
    if (static_cast<double>(height) > edgeLimit) {
        scale = std::min(scale, edgeLimit / static_cast<double>(height));
    }
    const double pixels = static_cast<double>(width) * static_cast<double>(height) * scale * scale;
    if (pixels > static_cast<double>(kCollageMaxOutputPixels)) {
        scale *= std::sqrt(static_cast<double>(kCollageMaxOutputPixels) / pixels);
    }
    if (scale < 1.0) {
        width = std::max(1, static_cast<int>(std::floor(static_cast<double>(width) * scale)));
        height = std::max(1, static_cast<int>(std::floor(static_cast<double>(height) * scale)));
    }
    while (static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) > kCollageMaxOutputPixels) {
        if (width >= height && width > 1) --width;
        else if (height > 1) --height;
        else break;
    }
}

void ResolveCollageCanvasDimensions(
    int naturalWidth,
    int naturalHeight,
    const CollageStyleOptions& style,
    int& outWidth,
    int& outHeight,
    bool* outClampedByBudget) noexcept {
    naturalWidth = std::max(1, naturalWidth);
    naturalHeight = std::max(1, naturalHeight);
    const double aspect = static_cast<double>(naturalWidth) / static_cast<double>(naturalHeight);

    int w = naturalWidth;
    int h = naturalHeight;
    if (style.outputSizeLock == CollageOutputSizeLock::Width && style.targetOutputWidth > 0) {
        w = std::max(64, style.targetOutputWidth);
        h = std::max(1, static_cast<int>(std::lround(static_cast<double>(w) / aspect)));
    } else if (style.outputSizeLock == CollageOutputSizeLock::Height && style.targetOutputHeight > 0) {
        h = std::max(64, style.targetOutputHeight);
        w = std::max(1, static_cast<int>(std::lround(static_cast<double>(h) * aspect)));
    }

    const int preW = w;
    const int preH = h;
    const std::uint32_t clampedEdge = std::clamp(
        style.maxOutputEdge, kCollageMinOutputEdge, kCollageMaxOutputEdge);
    ClampCollageCanvasTo30Mp(w, h, clampedEdge);
    outWidth = w;
    outHeight = h;
    if (outClampedByBudget) {
        *outClampedByBudget = (w != preW || h != preH);
    }
}

namespace {

float NaturalAspect(const CollageSliceNode& node, const std::vector<CollageSourceItem>& items) noexcept {
    if (node.axis == CollageSliceSplitAxis::None) {
        return ItemAspect(items, node.itemIndex);
    }
    if (node.children.empty()) return 1.0f;
    if (node.axis == CollageSliceSplitAxis::VerticalStack) {
        float sum = 0.0f;
        for (const auto& child : node.children) {
            sum += NaturalAspect(child, items);
        }
        return std::max(0.05f, sum);
    }
    float invSum = 0.0f;
    for (const auto& child : node.children) {
        invSum += 1.0f / std::max(0.05f, NaturalAspect(child, items));
    }
    return invSum > 0.0f ? (1.0f / invSum) : 1.0f;
}

std::vector<float> EffectiveWeights(const CollageSliceNode& node, const std::vector<CollageSourceItem>& items) {
    const std::size_t n = node.children.size();
    std::vector<float> weights(n, 1.0f);
    if (node.weights.size() == n) {
        float sum = 0.0f;
        for (std::size_t i = 0u; i < n; ++i) {
            weights[i] = (std::isfinite(node.weights[i]) && node.weights[i] > 0.01f) ? node.weights[i] : 0.01f;
            sum += weights[i];
        }
        if (sum > 0.0f) {
            for (float& w : weights) w /= sum;
            return weights;
        }
    }
    float sum = 0.0f;
    for (std::size_t i = 0u; i < n; ++i) {
        const float r = std::max(0.05f, NaturalAspect(node.children[i], items));
        weights[i] = (node.axis == CollageSliceSplitAxis::VerticalStack) ? r : (1.0f / r);
        sum += weights[i];
    }
    if (sum > 0.0f) {
        for (float& w : weights) w /= sum;
    } else if (n > 0u) {
        std::fill(weights.begin(), weights.end(), 1.0f / static_cast<float>(n));
    }
    return weights;
}

std::vector<int> PartitionPixels(int available, const std::vector<float>& weights) {
    const std::size_t n = weights.size();
    std::vector<int> sizes(n, 0);
    if (n == 0u || available <= 0) return sizes;
    if (n == 1u) {
        sizes[0] = available;
        return sizes;
    }
    double sumW = 0.0;
    for (float w : weights) sumW += static_cast<double>(std::max(0.0001f, w));
    int assigned = 0;
    std::vector<std::pair<double, std::size_t>> remainders;
    remainders.reserve(n);
    for (std::size_t i = 0u; i < n; ++i) {
        const double exact = static_cast<double>(available) * (static_cast<double>(std::max(0.0001f, weights[i])) / sumW);
        const int floorVal = std::max(1, static_cast<int>(std::floor(exact)));
        sizes[i] = floorVal;
        assigned += floorVal;
        remainders.emplace_back(exact - static_cast<double>(floorVal), i);
    }
    if (assigned < available) {
        std::sort(remainders.begin(), remainders.end(),
            [](const auto& a, const auto& b) { return a.first > b.first; });
        int deficit = available - assigned;
        for (std::size_t i = 0u; deficit > 0; ++i, --deficit) {
            ++sizes[remainders[i % n].second];
        }
    } else if (assigned > available) {
        std::sort(remainders.begin(), remainders.end(),
            [](const auto& a, const auto& b) { return a.first < b.first; });
        int excess = assigned - available;
        for (std::size_t pass = 0u; excess > 0 && pass < n * 4u; ++pass) {
            const std::size_t idx = remainders[pass % n].second;
            if (sizes[idx] > 1) {
                --sizes[idx];
                --excess;
            }
        }
    }
    return sizes;
}

void ResolveNodeRecursive(
    const CollageSliceNode& node,
    const CollageRect& bounds,
    int gap,
    const std::vector<CollageSourceItem>& items,
    std::vector<std::size_t>& path,
    std::vector<CollageCellPlacement>& outCells,
    std::vector<CollageDividerHandle>& outDividers) {
    if (bounds.Empty()) return;
    if (node.axis == CollageSliceSplitAxis::None || node.children.empty()) {
        if (node.itemIndex < 0 || static_cast<std::size_t>(node.itemIndex) >= items.size()) return;
        const auto& item = items[static_cast<std::size_t>(node.itemIndex)];
        const float slotAspect = static_cast<float>(bounds.Width()) / static_cast<float>(std::max(1, bounds.Height()));
        float cropLoss = 0.0f;
        const CollageRectF crop = ComputeCoverCropRect(ItemAspect(items, node.itemIndex), slotAspect, item.panU, item.panV, &cropLoss);
        CollageCellPlacement cell;
        cell.itemIndex = node.itemIndex;
        cell.destRect = bounds;
        cell.srcCropNorm = crop;
        cell.cropLoss = cropLoss;
        outCells.push_back(cell);
        return;
    }

    const std::size_t n = node.children.size();
    const bool verticalStack = (node.axis == CollageSliceSplitAxis::VerticalStack);
    const int span = verticalStack ? bounds.Width() : bounds.Height();
    const int effectiveGap = (n > 1u) ? std::min(gap, std::max(0, (span - static_cast<int>(n)) / static_cast<int>(n - 1u))) : 0;
    const int usable = std::max(static_cast<int>(n), span - effectiveGap * static_cast<int>(n - 1u));
    const std::vector<float> weights = EffectiveWeights(node, items);
    const std::vector<int> sizes = PartitionPixels(usable, weights);

    int cursor = verticalStack ? bounds.left : bounds.top;
    for (std::size_t i = 0u; i < n; ++i) {
        CollageRect childRect = bounds;
        if (verticalStack) {
            childRect.left = cursor;
            childRect.right = (i + 1u == n) ? bounds.right : std::min(bounds.right, cursor + sizes[i]);
        } else {
            childRect.top = cursor;
            childRect.bottom = (i + 1u == n) ? bounds.bottom : std::min(bounds.bottom, cursor + sizes[i]);
        }

        path.push_back(i);
        ResolveNodeRecursive(node.children[i], childRect, gap, items, path, outCells, outDividers);
        path.pop_back();

        if (i + 1u < n) {
            const int divStart = verticalStack ? childRect.right : childRect.bottom;
            const int divEnd = divStart + effectiveGap;
            const int hitHalf = std::max(6, effectiveGap / 2 + 4);
            const int divCenter = divStart + effectiveGap / 2;
            CollageDividerHandle handle;
            handle.nodePath = path;
            handle.splitIndex = i;
            handle.verticalLine = verticalStack;
            handle.parentBounds = bounds;
            if (verticalStack) {
                handle.bounds = CollageRect{divCenter - hitHalf, bounds.top, divCenter + hitHalf, bounds.bottom};
            } else {
                handle.bounds = CollageRect{bounds.left, divCenter - hitHalf, bounds.right, divCenter + hitHalf};
            }
            outDividers.push_back(std::move(handle));
            cursor = divEnd;
        }
    }
}

void PopulateDefaultWeights(CollageSliceNode& node, const std::vector<CollageSourceItem>& items) {
    if (node.axis == CollageSliceSplitAxis::None || node.children.empty()) return;
    for (auto& child : node.children) {
        PopulateDefaultWeights(child, items);
    }
    if (node.weights.size() != node.children.size()) {
        node.weights = EffectiveWeights(node, items);
    }
}

float ComputeDefaultTargetCanvasAspect(const std::vector<CollageSourceItem>& items) {
    if (items.empty()) return 1.0f;
    std::vector<float> ratios;
    ratios.reserve(items.size());
    int portraitCount = 0;
    int landscapeCount = 0;
    for (std::size_t i = 0u; i < items.size(); ++i) {
        const float r = ItemAspect(items, static_cast<int>(i));
        ratios.push_back(r);
        if (r < 0.88f) ++portraitCount;
        else if (r > 1.15f) ++landscapeCount;
    }
    const float med = MedianFloat(ratios, 1.0f);
    if (portraitCount > landscapeCount * 2) return 0.85f;
    if (landscapeCount > portraitCount * 2) return 1.35f;
    return std::clamp(0.5f * (1.0f + med), 0.78f, 1.40f);
}

float ScoreLayoutResult(
    const CollageLayoutResult& layout,
    const std::vector<CollageSourceItem>& items,
    float targetCanvasAspect,
    bool keepOrder) {
    if (!layout.Valid()) return 1e9f;
    double sumLogSq = 0.0;
    double maxLog = 0.0;
    double maxCropLoss = 0.0;
    std::vector<double> areas;
    areas.reserve(layout.cells.size());
    std::size_t count = 0u;
    double orderPenalty = 0.0;

    for (std::size_t ci = 0u; ci < layout.cells.size(); ++ci) {
        const auto& cell = layout.cells[ci];
        if (cell.itemIndex < 0 || static_cast<std::size_t>(cell.itemIndex) >= items.size()) continue;
        const float r = ItemAspect(items, cell.itemIndex);
        const float s = static_cast<float>(cell.destRect.Width()) / static_cast<float>(std::max(1, cell.destRect.Height()));
        const double d = std::abs(std::log(static_cast<double>(r) / static_cast<double>(std::max(0.05f, s))));
        sumLogSq += d * d;
        maxLog = std::max(maxLog, d);
        maxCropLoss = std::max(maxCropLoss, static_cast<double>(cell.cropLoss));
        areas.push_back(static_cast<double>(cell.destRect.Width()) * static_cast<double>(cell.destRect.Height()));
        ++count;
        if (!keepOrder) {
            const double disp = std::abs(static_cast<double>(ci) - static_cast<double>(cell.itemIndex)) /
                static_cast<double>(std::max<std::size_t>(1u, items.size()));
            orderPenalty += disp;
        }
    }
    if (count == 0u) return 1e9f;
    const double meanLogSq = sumLogSq / static_cast<double>(count);

    double areaMean = 0.0;
    for (double a : areas) areaMean += a;
    areaMean /= static_cast<double>(count);
    double areaVar = 0.0;
    if (areaMean > 1.0) {
        for (double a : areas) {
            const double rel = (a - areaMean) / areaMean;
            areaVar += rel * rel;
        }
        areaVar /= static_cast<double>(count);
    }

    const double actualCanvas = static_cast<double>(layout.canvasWidth) / static_cast<double>(std::max(1, layout.canvasHeight));
    const double canvasDiff = std::log(actualCanvas / static_cast<double>(std::max(0.25f, targetCanvasAspect)));
    const double excessCrop = std::max(0.0, maxCropLoss - 0.22);

    const double cost =
        4.0 * meanLogSq +
        8.0 * maxLog * maxLog +
        18.0 * excessCrop * excessCrop +
        0.55 * areaVar +
        0.75 * canvasDiff * canvasDiff +
        0.04 * (orderPenalty / static_cast<double>(count));
    return static_cast<float>(cost);
}

CollageSliceNode MakeStackNode(
    CollageSliceSplitAxis axis,
    std::vector<CollageSliceNode> children,
    std::vector<float> weights = {}) {
    if (children.size() == 1u) return std::move(children.front());
    CollageSliceNode node;
    node.axis = axis;
    node.children = std::move(children);
    node.weights = std::move(weights);
    return node;
}

CollageSliceNode BuildColumnGroupNode(
    const std::vector<int>& order,
    const std::vector<std::size_t>& splits,
    const std::vector<CollageSourceItem>& items,
    bool equalColumnWidths) {
    std::vector<CollageSliceNode> cols;
    std::size_t start = 0u;
    for (std::size_t end : splits) {
        std::vector<CollageSliceNode> colChildren;
        for (std::size_t k = start; k < end; ++k) {
            colChildren.push_back(CollageSliceNode::Leaf(order[k]));
        }
        cols.push_back(MakeStackNode(CollageSliceSplitAxis::HorizontalStack, std::move(colChildren)));
        start = end;
    }
    std::vector<float> colWeights;
    if (equalColumnWidths && cols.size() > 1u) {
        colWeights.assign(cols.size(), 1.0f / static_cast<float>(cols.size()));
    }
    CollageSliceNode root = MakeStackNode(CollageSliceSplitAxis::VerticalStack, std::move(cols), std::move(colWeights));
    PopulateDefaultWeights(root, items);
    return root;
}

CollageSliceNode BuildRowGroupNode(
    const std::vector<int>& order,
    const std::vector<std::size_t>& splits,
    const std::vector<CollageSourceItem>& items,
    bool equalRowHeights) {
    std::vector<CollageSliceNode> rows;
    std::size_t start = 0u;
    for (std::size_t end : splits) {
        std::vector<CollageSliceNode> rowChildren;
        for (std::size_t k = start; k < end; ++k) {
            rowChildren.push_back(CollageSliceNode::Leaf(order[k]));
        }
        rows.push_back(MakeStackNode(CollageSliceSplitAxis::VerticalStack, std::move(rowChildren)));
        start = end;
    }
    std::vector<float> rowWeights;
    if (equalRowHeights && rows.size() > 1u) {
        rowWeights.assign(rows.size(), 1.0f / static_cast<float>(rows.size()));
    }
    CollageSliceNode root = MakeStackNode(CollageSliceSplitAxis::HorizontalStack, std::move(rows), std::move(rowWeights));
    PopulateDefaultWeights(root, items);
    return root;
}

std::vector<std::size_t> PartitionDP(
    const std::vector<int>& order,
    std::size_t numGroups,
    const std::vector<CollageSourceItem>& items,
    bool isColumns,
    float targetCanvasAspect) {
    const std::size_t n = order.size();
    numGroups = std::clamp<std::size_t>(numGroups, 1u, std::max<std::size_t>(1u, n));
    if (numGroups == 1u) return {n};
    if (numGroups == n) {
        std::vector<std::size_t> splits(n);
        for (std::size_t i = 0u; i < n; ++i) splits[i] = i + 1u;
        return splits;
    }

    std::vector<double> prefix(n + 1u, 0.0);
    for (std::size_t i = 0u; i < n; ++i) {
        const double r = static_cast<double>(ItemAspect(items, order[i]));
        prefix[i + 1u] = prefix[i] + (isColumns ? (1.0 / r) : r);
    }
    const double total = prefix[n];
    const double idealByBalance = total / static_cast<double>(numGroups);
    const double idealByCanvas = isColumns
        ? (static_cast<double>(numGroups) / std::max(0.25, static_cast<double>(targetCanvasAspect)))
        : (static_cast<double>(numGroups) * std::max(0.25, static_cast<double>(targetCanvasAspect)));
    const double ideal = 0.72 * idealByBalance + 0.28 * idealByCanvas;

    const double kInf = 1e18;
    std::vector<std::vector<double>> dp(numGroups + 1u, std::vector<double>(n + 1u, kInf));
    std::vector<std::vector<std::size_t>> parent(numGroups + 1u, std::vector<std::size_t>(n + 1u, 0u));
    dp[0][0] = 0.0;

    for (std::size_t g = 1u; g <= numGroups; ++g) {
        for (std::size_t i = g; i <= n - (numGroups - g); ++i) {
            for (std::size_t j = g - 1u; j < i; ++j) {
                const double segSum = std::max(0.05, prefix[i] - prefix[j]);
                const double logDiff = std::log(segSum / std::max(0.05, ideal));
                const double cost = dp[g - 1u][j] + logDiff * logDiff;
                if (cost < dp[g][i]) {
                    dp[g][i] = cost;
                    parent[g][i] = j;
                }
            }
        }
    }

    std::vector<std::size_t> splits(numGroups, n);
    std::size_t cur = n;
    for (std::size_t g = numGroups; g >= 1u; --g) {
        splits[g - 1u] = cur;
        cur = parent[g][cur];
        if (g == 1u) break;
    }
    return splits;
}

std::vector<int> BuildAspectSortedOrder(const std::vector<CollageSourceItem>& items, bool ascending) {
    std::vector<int> order(items.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        const float ra = ItemAspect(items, a);
        const float rb = ItemAspect(items, b);
        return ascending ? (ra < rb) : (ra > rb);
    });
    return order;
}

std::string SliceTopologySignature(const CollageSliceNode& node) {
    if (node.axis == CollageSliceSplitAxis::None) {
        return "L" + std::to_string(node.itemIndex);
    }
    std::string sig = (node.axis == CollageSliceSplitAxis::HorizontalStack) ? "H(" : "V(";
    for (std::size_t i = 0u; i < node.children.size(); ++i) {
        if (i != 0u) sig += ",";
        sig += SliceTopologySignature(node.children[i]);
    }
    sig += ")";
    return sig;
}

CollageSliceNode BuildBestSubLayoutForItems(
    const std::vector<int>& subItems,
    const std::vector<CollageSourceItem>& allItems,
    bool preferColumns,
    float subTargetAspect) {
    const std::size_t m = subItems.size();
    if (m == 0u) return CollageSliceNode{};
    if (m == 1u) return CollageSliceNode::Leaf(subItems[0]);
    if (m == 2u) {
        auto root = MakeStackNode(
            preferColumns ? CollageSliceSplitAxis::VerticalStack : CollageSliceSplitAxis::HorizontalStack,
            {CollageSliceNode::Leaf(subItems[0]), CollageSliceNode::Leaf(subItems[1])});
        PopulateDefaultWeights(root, allItems);
        return root;
    }
    const std::size_t groups = (m <= 8u) ? 2u : 3u;
    if (preferColumns) {
        const auto splits = PartitionDP(subItems, groups, allItems, true, subTargetAspect);
        return BuildColumnGroupNode(subItems, splits, allItems, false);
    }
    const auto splits = PartitionDP(subItems, groups, allItems, false, subTargetAspect);
    return BuildRowGroupNode(subItems, splits, allItems, false);
}

void ComputeSourcePixelBounds(
    const CollageDecodedSourceView& src,
    const CollageRectF& norm,
    int& sx0, int& sy0, int& sx1, int& sy1) noexcept {
    sx0 = std::clamp(static_cast<int>(std::floor(norm.left * static_cast<float>(src.width))), 0, static_cast<int>(src.width) - 1);
    sy0 = std::clamp(static_cast<int>(std::floor(norm.top * static_cast<float>(src.height))), 0, static_cast<int>(src.height) - 1);
    sx1 = std::clamp(static_cast<int>(std::ceil(norm.right * static_cast<float>(src.width))), sx0 + 1, static_cast<int>(src.width));
    sy1 = std::clamp(static_cast<int>(std::ceil(norm.bottom * static_cast<float>(src.height))), sy0 + 1, static_cast<int>(src.height));
}

}  // namespace

std::pair<int, int> RecommendCollageGridDimensions(std::size_t itemCount) noexcept {
    if (itemCount <= 1u) return {1, 1};
    const int side = std::clamp(
        static_cast<int>(std::ceil(std::sqrt(static_cast<double>(itemCount)))),
        1, kCollageMaxGridAxis);
    return {side, side};
}

CollageColor ResolveCollageBackgroundColor(const CollageStyleOptions& style) noexcept {
    switch (style.backgroundKind) {
        case CollageBackgroundKind::White:
            return CollageColor{255u, 255u, 255u, 255u};
        case CollageBackgroundKind::Black:
            return CollageColor{18u, 18u, 18u, 255u};
        case CollageBackgroundKind::Transparent:
            return CollageColor{0u, 0u, 0u, 0u};
        case CollageBackgroundKind::Custom:
            return CollageColor{style.customBackground.r, style.customBackground.g, style.customBackground.b, 255u};
    }
    return CollageColor{255u, 255u, 255u, 255u};
}

CollageRectF ComputeCoverCropRect(
    float sourceAspect,
    float slotAspect,
    float panU,
    float panV,
    float* outCropLoss) noexcept {
    sourceAspect = ClampAspect(sourceAspect);
    slotAspect = std::max(0.05f, slotAspect);
    panU = std::clamp(panU, 0.0f, 1.0f);
    panV = std::clamp(panV, 0.0f, 1.0f);

    CollageRectF rect{0.0f, 0.0f, 1.0f, 1.0f};
    if (sourceAspect > slotAspect * 1.0005f) {
        const float keepW = std::clamp(slotAspect / sourceAspect, 0.05f, 1.0f);
        const float slack = 1.0f - keepW;
        rect.left = slack * panU;
        rect.right = rect.left + keepW;
        if (outCropLoss) *outCropLoss = 1.0f - keepW;
    } else if (slotAspect > sourceAspect * 1.0005f) {
        const float keepH = std::clamp(sourceAspect / slotAspect, 0.05f, 1.0f);
        const float slack = 1.0f - keepH;
        rect.top = slack * panV;
        rect.bottom = rect.top + keepH;
        if (outCropLoss) *outCropLoss = 1.0f - keepH;
    } else {
        if (outCropLoss) *outCropLoss = 0.0f;
    }
    return rect;
}

CollageLayoutResult BuildLongImageLayout(
    const std::vector<CollageSourceItem>& items,
    const CollageStyleOptions& style) {
    CollageLayoutResult result;
    result.variantLabel = L"纵向长图";
    if (items.empty()) return result;

    const int gap = ClampGap(style);
    const int pad = ClampPadding(style);
    const int refWidth = static_cast<int>(ComputeMaxDimension(items, true));

    double totalContentHeight = 0.0;
    std::vector<double> idealHeights(items.size(), 0.0);
    for (std::size_t i = 0u; i < items.size(); ++i) {
        const double r = static_cast<double>(ItemAspect(items, static_cast<int>(i)));
        idealHeights[i] = static_cast<double>(refWidth) / r;
        totalContentHeight += idealHeights[i];
    }

    const int origCanvasW = refWidth + pad * 2;
    const int origCanvasH = static_cast<int>(std::lround(totalContentHeight)) + pad * 2 +
        gap * static_cast<int>(items.size() - 1u);
    int canvasW = origCanvasW;
    int canvasH = origCanvasH;
    ResolveCollageCanvasDimensions(origCanvasW, origCanvasH, style, canvasW, canvasH);

    const double scale = std::min(
        static_cast<double>(canvasW) / static_cast<double>(std::max(1, origCanvasW)),
        static_cast<double>(canvasH) / static_cast<double>(std::max(1, origCanvasH)));
    const int scaledPad = std::max(0, static_cast<int>(std::lround(static_cast<double>(pad) * scale)));
    const int scaledGap = std::max(0, static_cast<int>(std::lround(static_cast<double>(gap) * scale)));
    const int contentW = std::max(1, canvasW - scaledPad * 2);

    std::vector<float> hWeights(items.size(), 1.0f);
    for (std::size_t i = 0u; i < items.size(); ++i) {
        hWeights[i] = static_cast<float>(std::max(1.0, idealHeights[i]));
    }
    const int usableH = std::max(static_cast<int>(items.size()),
        canvasH - scaledPad * 2 - scaledGap * static_cast<int>(items.size() - 1u));
    const std::vector<int> heights = PartitionPixels(usableH, hWeights);

    result.canvasWidth = canvasW;
    result.canvasHeight = canvasH;
    result.effectiveRows = static_cast<int>(items.size());
    result.effectiveCols = 1;
    result.cells.reserve(items.size());

    int y = scaledPad;
    for (std::size_t i = 0u; i < items.size(); ++i) {
        CollageCellPlacement cell;
        cell.itemIndex = static_cast<int>(i);
        cell.destRect = CollageRect{scaledPad, y, scaledPad + contentW,
            (i + 1u == items.size()) ? (canvasH - scaledPad) : (y + heights[i])};
        cell.srcCropNorm = CollageRectF{0.0f, 0.0f, 1.0f, 1.0f};
        cell.cropLoss = 0.0f;
        result.cells.push_back(cell);
        y += heights[i] + scaledGap;
    }
    return result;
}

CollageLayoutResult BuildWideImageLayout(
    const std::vector<CollageSourceItem>& items,
    const CollageStyleOptions& style) {
    CollageLayoutResult result;
    result.variantLabel = L"横向长图";
    if (items.empty()) return result;

    const int gap = ClampGap(style);
    const int pad = ClampPadding(style);
    const int refHeight = static_cast<int>(ComputeMaxDimension(items, false));

    double totalContentWidth = 0.0;
    std::vector<double> idealWidths(items.size(), 0.0);
    for (std::size_t i = 0u; i < items.size(); ++i) {
        const double r = static_cast<double>(ItemAspect(items, static_cast<int>(i)));
        idealWidths[i] = static_cast<double>(refHeight) * r;
        totalContentWidth += idealWidths[i];
    }

    const int origCanvasW = static_cast<int>(std::lround(totalContentWidth)) + pad * 2 +
        gap * static_cast<int>(items.size() - 1u);
    const int origCanvasH = refHeight + pad * 2;
    int canvasW = origCanvasW;
    int canvasH = origCanvasH;
    ResolveCollageCanvasDimensions(origCanvasW, origCanvasH, style, canvasW, canvasH);

    const double scale = std::min(
        static_cast<double>(canvasW) / static_cast<double>(std::max(1, origCanvasW)),
        static_cast<double>(canvasH) / static_cast<double>(std::max(1, origCanvasH)));
    const int scaledPad = std::max(0, static_cast<int>(std::lround(static_cast<double>(pad) * scale)));
    const int scaledGap = std::max(0, static_cast<int>(std::lround(static_cast<double>(gap) * scale)));
    const int contentH = std::max(1, canvasH - scaledPad * 2);

    std::vector<float> wWeights(items.size(), 1.0f);
    for (std::size_t i = 0u; i < items.size(); ++i) {
        wWeights[i] = static_cast<float>(std::max(1.0, idealWidths[i]));
    }
    const int usableW = std::max(static_cast<int>(items.size()),
        canvasW - scaledPad * 2 - scaledGap * static_cast<int>(items.size() - 1u));
    const std::vector<int> widths = PartitionPixels(usableW, wWeights);

    result.canvasWidth = canvasW;
    result.canvasHeight = canvasH;
    result.effectiveRows = 1;
    result.effectiveCols = static_cast<int>(items.size());
    result.cells.reserve(items.size());

    int x = scaledPad;
    for (std::size_t i = 0u; i < items.size(); ++i) {
        CollageCellPlacement cell;
        cell.itemIndex = static_cast<int>(i);
        cell.destRect = CollageRect{x, scaledPad,
            (i + 1u == items.size()) ? (canvasW - scaledPad) : (x + widths[i]),
            scaledPad + contentH};
        cell.srcCropNorm = CollageRectF{0.0f, 0.0f, 1.0f, 1.0f};
        cell.cropLoss = 0.0f;
        result.cells.push_back(cell);
        x += widths[i] + scaledGap;
    }
    return result;
}

CollageLayoutResult BuildGridCollageLayout(
    const std::vector<CollageSourceItem>& items,
    const CollageStyleOptions& style) {
    CollageLayoutResult result;
    if (items.empty()) return result;

    int rows = style.gridRows;
    int cols = style.gridCols;
    if (style.gridAutoDimensions || rows <= 0 || cols <= 0) {
        const auto rec = RecommendCollageGridDimensions(items.size());
        rows = rec.first;
        cols = rec.second;
    }
    rows = std::clamp(rows, 1, kCollageMaxGridAxis);
    cols = std::clamp(cols, 1, kCollageMaxGridAxis);

    const int gap = ClampGap(style);
    const int pad = ClampPadding(style);

    float cellAspect = 1.0f;
    if (!style.gridSquareCells) {
        std::vector<float> ratios;
        ratios.reserve(items.size());
        for (std::size_t i = 0u; i < items.size(); ++i) {
            ratios.push_back(ItemAspect(items, static_cast<int>(i)));
        }
        cellAspect = std::clamp(MedianFloat(ratios, 1.0f), 0.55f, 1.85f);
    }

    const int refCellBase = static_cast<int>(std::clamp<std::uint32_t>(
        ComputeReferenceDimension(items, true), 480u, 2000u));
    const int cellW = refCellBase;
    const int cellH = std::max(1, static_cast<int>(std::lround(static_cast<double>(cellW) / static_cast<double>(cellAspect))));

    const int origW = cols * cellW + pad * 2 + gap * (cols - 1);
    const int origH = rows * cellH + pad * 2 + gap * (rows - 1);
    int canvasW = origW;
    int canvasH = origH;
    ResolveCollageCanvasDimensions(origW, origH, style, canvasW, canvasH);

    const double scale = std::min(
        static_cast<double>(canvasW) / static_cast<double>(std::max(1, origW)),
        static_cast<double>(canvasH) / static_cast<double>(std::max(1, origH)));
    const int scaledPad = std::max(0, static_cast<int>(std::lround(static_cast<double>(pad) * scale)));
    const int scaledGap = std::max(0, static_cast<int>(std::lround(static_cast<double>(gap) * scale)));

    const int usableW = std::max(cols, canvasW - scaledPad * 2 - scaledGap * (cols - 1));
    const int usableH = std::max(rows, canvasH - scaledPad * 2 - scaledGap * (rows - 1));
    const std::vector<int> colWidths = PartitionPixels(usableW, std::vector<float>(static_cast<std::size_t>(cols), 1.0f));
    const std::vector<int> rowHeights = PartitionPixels(usableH, std::vector<float>(static_cast<std::size_t>(rows), 1.0f));

    result.canvasWidth = canvasW;
    result.canvasHeight = canvasH;
    result.effectiveRows = rows;
    result.effectiveCols = cols;
    result.variantLabel = L"规整 " + std::to_wstring(rows) + L"×" + std::to_wstring(cols);
    result.cells.reserve(static_cast<std::size_t>(rows) * static_cast<std::size_t>(cols));

    int y = scaledPad;
    std::size_t slotIdx = 0u;
    for (int r = 0; r < rows; ++r) {
        const int cellTop = y;
        const int cellBottom = (r + 1 == rows) ? (canvasH - scaledPad) : (y + rowHeights[static_cast<std::size_t>(r)]);
        int x = scaledPad;
        for (int c = 0; c < cols; ++c) {
            const int cellLeft = x;
            const int cellRight = (c + 1 == cols) ? (canvasW - scaledPad) : (x + colWidths[static_cast<std::size_t>(c)]);
            CollageCellPlacement cell;
            if (slotIdx < items.size()) {
                cell.itemIndex = static_cast<int>(slotIdx);
                const float itemAspect = ItemAspect(items, cell.itemIndex);
                const float boxW = static_cast<float>(std::max(1, cellRight - cellLeft));
                const float boxH = static_cast<float>(std::max(1, cellBottom - cellTop));
                const float boxAspect = boxW / boxH;
                if (style.gridFitMode == CollageCellFitMode::Cover) {
                    cell.destRect = CollageRect{cellLeft, cellTop, cellRight, cellBottom};
                    float loss = 0.0f;
                    cell.srcCropNorm = ComputeCoverCropRect(
                        itemAspect, boxAspect, items[slotIdx].panU, items[slotIdx].panV, &loss);
                    cell.cropLoss = loss;
                    result.maxCropLoss = std::max(result.maxCropLoss, loss);
                } else {
                    int fitW = static_cast<int>(boxW);
                    int fitH = static_cast<int>(boxH);
                    if (itemAspect > boxAspect) {
                        fitH = std::max(1, static_cast<int>(std::lround(boxW / itemAspect)));
                    } else {
                        fitW = std::max(1, static_cast<int>(std::lround(boxH * itemAspect)));
                    }
                    const int dx = (cellRight - cellLeft - fitW) / 2;
                    const int dy = (cellBottom - cellTop - fitH) / 2;
                    cell.destRect = CollageRect{cellLeft + dx, cellTop + dy, cellLeft + dx + fitW, cellTop + dy + fitH};
                    cell.srcCropNorm = CollageRectF{0.0f, 0.0f, 1.0f, 1.0f};
                    cell.cropLoss = 0.0f;
                }
            } else {
                cell.itemIndex = -1;
                cell.destRect = CollageRect{cellLeft, cellTop, cellRight, cellBottom};
                cell.srcCropNorm = CollageRectF{0.0f, 0.0f, 1.0f, 1.0f};
                cell.cropLoss = 0.0f;
            }
            result.cells.push_back(cell);
            ++slotIdx;
            x = cellRight + scaledGap;
        }
        y = cellBottom + scaledGap;
    }
    return result;
}

CollageLayoutResult ResolveSliceTreeLayout(
    const CollageSliceNode& root,
    const std::vector<CollageSourceItem>& items,
    const CollageStyleOptions& style,
    const std::wstring& variantLabel,
    float explicitCanvasAspect) {
    CollageLayoutResult result;
    result.variantLabel = variantLabel;
    result.root = root;
    if (items.empty()) return result;

    const int gap = ClampGap(style);
    const int pad = ClampPadding(style);

    const float natAspect = std::clamp(NaturalAspect(root, items), 0.35f, 2.85f);
    const float canvasAspect = (explicitCanvasAspect > 0.1f)
        ? std::clamp(explicitCanvasAspect, 0.35f, 2.85f)
        : natAspect;

    const std::uint32_t maxSourceLong = std::max(
        ComputeMaxDimension(items, true),
        ComputeMaxDimension(items, false));
    const std::uint32_t desiredLong = std::clamp<std::uint32_t>(
        static_cast<std::uint32_t>(std::lround(static_cast<double>(std::max(1400u, maxSourceLong)) *
            std::sqrt(static_cast<double>(items.size())))),
        1600u, 7200u);
    int contentW = 0;
    int contentH = 0;
    if (canvasAspect >= 1.0f) {
        contentW = std::max(64, static_cast<int>(desiredLong) - pad * 2);
        contentH = std::max(64, static_cast<int>(std::lround(static_cast<double>(contentW) / static_cast<double>(canvasAspect))));
    } else {
        contentH = std::max(64, static_cast<int>(desiredLong) - pad * 2);
        contentW = std::max(64, static_cast<int>(std::lround(static_cast<double>(contentH) * static_cast<double>(canvasAspect))));
    }

    const int origW = contentW + pad * 2;
    const int origH = contentH + pad * 2;
    int canvasW = origW;
    int canvasH = origH;
    ResolveCollageCanvasDimensions(origW, origH, style, canvasW, canvasH);
    const double scale = std::min(
        static_cast<double>(canvasW) / static_cast<double>(std::max(1, origW)),
        static_cast<double>(canvasH) / static_cast<double>(std::max(1, origH)));
    const int effGap = std::max(0, static_cast<int>(std::lround(static_cast<double>(gap) * scale)));
    const int effPad = std::min(std::max(0, static_cast<int>(std::lround(static_cast<double>(pad) * scale))),
        std::min(canvasW, canvasH) / 6);

    result.canvasWidth = canvasW;
    result.canvasHeight = canvasH;
    result.root = root;
    PopulateDefaultWeights(result.root, items);

    std::vector<std::size_t> path;
    ResolveNodeRecursive(
        result.root,
        CollageRect{effPad, effPad, canvasW - effPad, canvasH - effPad},
        effGap,
        items,
        path,
        result.cells,
        result.dividers);

    float maxLoss = 0.0f;
    for (const auto& cell : result.cells) {
        maxLoss = std::max(maxLoss, cell.cropLoss);
    }
    result.maxCropLoss = maxLoss;
    return result;
}

std::vector<CollageLayoutResult> BuildSmartCollageCandidates(
    const std::vector<CollageSourceItem>& items,
    const CollageStyleOptions& style) {
    std::vector<CollageLayoutResult> candidates;
    const std::size_t n = items.size();
    if (n == 0u) return candidates;

    if (n == 1u) {
        CollageSliceNode leaf = CollageSliceNode::Leaf(0);
        candidates.push_back(ResolveSliceTreeLayout(leaf, items, style, L"单图画布"));
        return candidates;
    }

    const float targetCanvas = ComputeDefaultTargetCanvasAspect(items);
    std::vector<int> originalOrder(n);
    std::iota(originalOrder.begin(), originalOrder.end(), 0);

    std::vector<std::vector<int>> orders;
    orders.push_back(originalOrder);
    if (style.smartAllowReorder && n >= 3u) {
        auto asc = BuildAspectSortedOrder(items, true);
        if (asc != originalOrder) orders.push_back(std::move(asc));
        auto desc = BuildAspectSortedOrder(items, false);
        if (desc != originalOrder && (orders.size() < 2u || desc != orders[1])) {
            orders.push_back(std::move(desc));
        }
    }

    struct ScoredCandidate {
        std::string signature;
        std::string family;
        CollageLayoutResult layout;
    };
    std::vector<ScoredCandidate> pool;

    auto addCandidate = [&](CollageSliceNode tree, const std::wstring& label,
            const std::string& family, float explicitAspect = 0.0f) {
        PopulateDefaultWeights(tree, items);
        CollageLayoutResult resolved = ResolveSliceTreeLayout(tree, items, style, label, explicitAspect);
        if (!resolved.Valid()) return;
        resolved.score = ScoreLayoutResult(resolved, items, targetCanvas, !style.smartAllowReorder);
        std::string sig = SliceTopologySignature(resolved.root);
        if (explicitAspect > 0.1f) {
            sig += "@eq";
        }
        pool.push_back(ScoredCandidate{std::move(sig), family, std::move(resolved)});
    };

    if (n == 2u) {
        addCandidate(MakeStackNode(CollageSliceSplitAxis::VerticalStack,
            {CollageSliceNode::Leaf(0), CollageSliceNode::Leaf(1)}), L"左右并排", "cols2");
        addCandidate(MakeStackNode(CollageSliceSplitAxis::HorizontalStack,
            {CollageSliceNode::Leaf(0), CollageSliceNode::Leaf(1)}), L"上下拼接", "rows2");
    } else {
        const std::size_t maxCols = std::min<std::size_t>(n <= 6u ? 3u : 4u, n - 1u);
        for (const auto& order : orders) {
            for (std::size_t cols = 2u; cols <= maxCols; ++cols) {
                const auto splits = PartitionDP(order, cols, items, true, targetCanvas);
                addCandidate(BuildColumnGroupNode(order, splits, items, false),
                    L"智能" + std::to_wstring(cols) + L"列", "cols" + std::to_string(cols));
                addCandidate(BuildColumnGroupNode(order, splits, items, true),
                    L"等宽" + std::to_wstring(cols) + L"列", "eqcols" + std::to_string(cols), targetCanvas);
            }
        }

        const std::size_t maxRows = std::min<std::size_t>(n <= 6u ? 3u : 5u, n - 1u);
        for (const auto& order : orders) {
            for (std::size_t rows = 2u; rows <= maxRows; ++rows) {
                const auto splits = PartitionDP(order, rows, items, false, targetCanvas);
                addCandidate(BuildRowGroupNode(order, splits, items, false),
                    L"智能" + std::to_wstring(rows) + L"行", "rows" + std::to_string(rows));
            }
        }

        std::vector<float> ratios(n);
        for (std::size_t i = 0u; i < n; ++i) ratios[i] = ItemAspect(items, static_cast<int>(i));
        const float medianR = MedianFloat(ratios, 1.0f);

        int widestIdx = 0;
        int tallestIdx = 0;
        for (std::size_t i = 1u; i < n; ++i) {
            if (ratios[i] > ratios[static_cast<std::size_t>(widestIdx)]) widestIdx = static_cast<int>(i);
            if (ratios[i] < ratios[static_cast<std::size_t>(tallestIdx)]) tallestIdx = static_cast<int>(i);
        }

        const bool hasWideHero = ratios[static_cast<std::size_t>(widestIdx)] >= 1.28f &&
            (ratios[static_cast<std::size_t>(widestIdx)] >= medianR * 1.18f || ratios[static_cast<std::size_t>(widestIdx)] >= 1.45f);
        if (hasWideHero && (style.smartAllowReorder || widestIdx == 0 || widestIdx == static_cast<int>(n - 1u))) {
            std::vector<int> rest;
            rest.reserve(n - 1u);
            for (int idx : (style.smartAllowReorder ? BuildAspectSortedOrder(items, true) : originalOrder)) {
                if (idx != widestIdx) rest.push_back(idx);
            }
            CollageSliceNode subCols = BuildBestSubLayoutForItems(rest, items, true, std::max(0.85f, targetCanvas));
            if (style.smartAllowReorder || widestIdx == 0) {
                addCandidate(MakeStackNode(CollageSliceSplitAxis::HorizontalStack,
                    {CollageSliceNode::Leaf(widestIdx), subCols}), L"横图置顶跨栏", "hero_top");
            }
            if (style.smartAllowReorder || widestIdx == static_cast<int>(n - 1u)) {
                addCandidate(MakeStackNode(CollageSliceSplitAxis::HorizontalStack,
                    {std::move(subCols), CollageSliceNode::Leaf(widestIdx)}), L"横图置底跨栏", "hero_bottom");
            }
        }

        const bool hasTallHero = ratios[static_cast<std::size_t>(tallestIdx)] <= 0.78f &&
            (ratios[static_cast<std::size_t>(tallestIdx)] <= medianR * 0.84f || ratios[static_cast<std::size_t>(tallestIdx)] <= 0.68f);
        if (hasTallHero && (style.smartAllowReorder || tallestIdx == 0 || tallestIdx == static_cast<int>(n - 1u))) {
            std::vector<int> rest;
            rest.reserve(n - 1u);
            for (int idx : (style.smartAllowReorder ? BuildAspectSortedOrder(items, false) : originalOrder)) {
                if (idx != tallestIdx) rest.push_back(idx);
            }
            CollageSliceNode subRows = BuildBestSubLayoutForItems(rest, items, false, std::min(1.15f, targetCanvas));
            if (style.smartAllowReorder || tallestIdx == 0) {
                addCandidate(MakeStackNode(CollageSliceSplitAxis::VerticalStack,
                    {CollageSliceNode::Leaf(tallestIdx), subRows}), L"竖图左侧通栏", "tall_left");
            }
            if (style.smartAllowReorder || tallestIdx == static_cast<int>(n - 1u)) {
                addCandidate(MakeStackNode(CollageSliceSplitAxis::VerticalStack,
                    {std::move(subRows), CollageSliceNode::Leaf(tallestIdx)}), L"竖图右侧通栏", "tall_right");
            }
        }

        if (n == 5u && style.smartAllowReorder) {
            const auto asc = BuildAspectSortedOrder(items, true);
            addCandidate(BuildColumnGroupNode(asc, {2u, 5u}, items, false), L"左2右3混排", "mix5");
            addCandidate(BuildColumnGroupNode(asc, {2u, 5u}, items, true), L"等宽2+3混排", "eqmix5", targetCanvas);
        }
    }

    std::sort(pool.begin(), pool.end(), [](const ScoredCandidate& a, const ScoredCandidate& b) {
        return a.layout.score < b.layout.score;
    });

    std::set<std::string> seenSigs;
    std::set<std::string> seenFamilies;
    for (auto& entry : pool) {
        if (entry.layout.maxCropLoss > 0.35f) continue;
        if (seenFamilies.count(entry.family) == 0u && seenSigs.insert(entry.signature).second) {
            seenFamilies.insert(entry.family);
            candidates.push_back(std::move(entry.layout));
            if (candidates.size() >= 6u) break;
        }
    }
    if (candidates.size() < 6u) {
        for (auto& entry : pool) {
            if (!entry.layout.Valid()) continue;
            if (seenSigs.insert(entry.signature).second) {
                candidates.push_back(std::move(entry.layout));
                if (candidates.size() >= 6u) break;
            }
        }
    }

    if (candidates.empty()) {
        candidates.push_back(BuildGridCollageLayout(items, style));
    }
    return candidates;
}

bool CompositeCollageCanvas(
    const CollageLayoutResult& layout,
    const CollageStyleOptions& style,
    const std::vector<CollageDecodedSourceView>& sources,
    std::vector<std::uint8_t>& outBgra,
    const std::function<bool()>& cancelled) {
    if (!layout.Valid()) return false;
    const std::uint64_t canvasPixels = static_cast<std::uint64_t>(layout.canvasWidth) *
        static_cast<std::uint64_t>(layout.canvasHeight);
    if (canvasPixels == 0ull || canvasPixels > kCollageMaxOutputPixels) return false;
    const std::uint64_t totalBytes = canvasPixels * 4ull;
    if (totalBytes > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) return false;

    outBgra.resize(static_cast<std::size_t>(totalBytes));

    const CollageColor bg = ResolveCollageBackgroundColor(style);
    const std::uint8_t bgA = bg.a;
    const std::uint8_t bgB = static_cast<std::uint8_t>((static_cast<unsigned>(bg.b) * bgA + 127u) / 255u);
    const std::uint8_t bgG = static_cast<std::uint8_t>((static_cast<unsigned>(bg.g) * bgA + 127u) / 255u);
    const std::uint8_t bgR = static_cast<std::uint8_t>((static_cast<unsigned>(bg.r) * bgA + 127u) / 255u);
    for (std::size_t offset = 0u; offset < outBgra.size(); offset += 4u) {
        outBgra[offset + 0u] = bgB;
        outBgra[offset + 1u] = bgG;
        outBgra[offset + 2u] = bgR;
        outBgra[offset + 3u] = bgA;
    }

    const int cw = layout.canvasWidth;
    const int ch = layout.canvasHeight;
    for (const auto& cell : layout.cells) {
        if (cancelled && cancelled()) return false;
        if (cell.itemIndex < 0 || static_cast<std::size_t>(cell.itemIndex) >= sources.size()) continue;
        const auto& src = sources[static_cast<std::size_t>(cell.itemIndex)];
        if (!src.Valid()) continue;

        const int dx0 = std::clamp(cell.destRect.left, 0, cw);
        const int dy0 = std::clamp(cell.destRect.top, 0, ch);
        const int dx1 = std::clamp(cell.destRect.right, dx0, cw);
        const int dy1 = std::clamp(cell.destRect.bottom, dy0, ch);
        const int dstW = dx1 - dx0;
        const int dstH = dy1 - dy0;
        if (dstW <= 0 || dstH <= 0) continue;

        int sx0 = 0, sy0 = 0, sx1 = 0, sy1 = 0;
        ComputeSourcePixelBounds(src, cell.srcCropNorm, sx0, sy0, sx1, sy1);
        const double srcSpanW = static_cast<double>(sx1 - sx0);
        const double srcSpanH = static_cast<double>(sy1 - sy0);

        for (int row = 0; row < dstH; ++row) {
            if ((row & 63) == 0 && cancelled && cancelled()) return false;
            const double sy = static_cast<double>(sy0) + (static_cast<double>(row) + 0.5) * (srcSpanH / static_cast<double>(dstH)) - 0.5;
            const int y0 = std::clamp(static_cast<int>(std::floor(sy)), sy0, sy1 - 1);
            const int y1 = std::min(sy1 - 1, y0 + 1);
            const double fy = std::clamp(sy - static_cast<double>(y0), 0.0, 1.0);
            const std::uint8_t* row0 = src.bgra + static_cast<std::size_t>(y0) * src.stride;
            const std::uint8_t* row1 = src.bgra + static_cast<std::size_t>(y1) * src.stride;
            std::uint8_t* dstRow = outBgra.data() + (static_cast<std::size_t>(dy0 + row) * static_cast<std::size_t>(cw) + static_cast<std::size_t>(dx0)) * 4u;

            for (int col = 0; col < dstW; ++col) {
                const double sx = static_cast<double>(sx0) + (static_cast<double>(col) + 0.5) * (srcSpanW / static_cast<double>(dstW)) - 0.5;
                const int x0 = std::clamp(static_cast<int>(std::floor(sx)), sx0, sx1 - 1);
                const int x1 = std::min(sx1 - 1, x0 + 1);
                const double fx = std::clamp(sx - static_cast<double>(x0), 0.0, 1.0);

                const std::uint8_t* p00 = row0 + static_cast<std::size_t>(x0) * 4u;
                const std::uint8_t* p10 = row0 + static_cast<std::size_t>(x1) * 4u;
                const std::uint8_t* p01 = row1 + static_cast<std::size_t>(x0) * 4u;
                const std::uint8_t* p11 = row1 + static_cast<std::size_t>(x1) * 4u;

                const double w00 = (1.0 - fx) * (1.0 - fy);
                const double w10 = fx * (1.0 - fy);
                const double w01 = (1.0 - fx) * fy;
                const double w11 = fx * fy;

                std::uint8_t sample[4]{};
                for (int chIdx = 0; chIdx < 4; ++chIdx) {
                    const double val =
                        w00 * static_cast<double>(p00[chIdx]) +
                        w10 * static_cast<double>(p10[chIdx]) +
                        w01 * static_cast<double>(p01[chIdx]) +
                        w11 * static_cast<double>(p11[chIdx]);
                    sample[chIdx] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(val)), 0, 255));
                }

                const unsigned sA = sample[3];
                std::uint8_t* dst = dstRow + static_cast<std::size_t>(col) * 4u;
                if (sA == 255u) {
                    dst[0] = sample[0];
                    dst[1] = sample[1];
                    dst[2] = sample[2];
                    dst[3] = 255u;
                } else if (sA > 0u) {
                    const unsigned invA = 255u - sA;
                    for (int chIdx = 0; chIdx < 4; ++chIdx) {
                        const unsigned blended = static_cast<unsigned>(sample[chIdx]) +
                            (static_cast<unsigned>(dst[chIdx]) * invA + 127u) / 255u;
                        dst[chIdx] = static_cast<std::uint8_t>(std::min(255u, blended));
                    }
                }
            }
        }
    }
    return true;
}

}  // namespace fasticc
