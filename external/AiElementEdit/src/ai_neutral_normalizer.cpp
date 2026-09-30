#include "ai_neutral_normalizer.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace qiewer::aiedit {
namespace {

bool Near(double a, double b) noexcept {
    return std::fabs(a - b) <= 1e-6;
}

bool SameBounds(const AiRectF& a, const AiRectF& b) noexcept {
    if (a.Valid() != b.Valid()) return false;
    if (!a.Valid()) return true;
    return Near(a.left, b.left) && Near(a.bottom, b.bottom) &&
        Near(a.right, b.right) && Near(a.top, b.top);
}

bool SameTransform(const AiNeutralAffineTransform& a, const AiNeutralAffineTransform& b) noexcept {
    return Near(a.a, b.a) && Near(a.b, b.b) && Near(a.c, b.c) &&
        Near(a.d, b.d) && Near(a.e, b.e) && Near(a.f, b.f);
}

bool SameGeometry(const AiNeutralPathGeometry& a, const AiNeutralPathGeometry& b) noexcept {
    if (a.points.size() != b.points.size() || a.points.empty()) return false;
    for (std::size_t i = 0; i < a.points.size(); ++i) {
        const auto& x = a.points[i];
        const auto& y = b.points[i];
        if (x.verb != y.verb || x.closesContour != y.closesContour ||
            !Near(x.x, y.x) || !Near(x.y, y.y)) return false;
    }
    return true;
}

bool HasClipMask(const AiNeutralNode& node) noexcept {
    return !node.clipMask.clipKey.empty() || !node.clipMask.maskKey.empty() ||
        node.clipMask.knownUnsupported;
}

bool IsFillOnlyPath(const AiNeutralNode& node) noexcept {
    return node.kind == AiNeutralNodeKind::Path && node.style.fillEnabled &&
        !node.style.strokeEnabled && !node.style.gradient;
}

bool IsStrokeOnlyPath(const AiNeutralNode& node) noexcept {
    return node.kind == AiNeutralNodeKind::Path && !node.style.fillEnabled &&
        node.style.strokeEnabled && !node.style.gradient;
}

bool CanMergePathPair(const AiNeutralNode& first, const AiNeutralNode& second) noexcept {
    if (first.localRasterFallback || second.localRasterFallback ||
        !first.children.empty() || !second.children.empty() ||
        !SameTransform(first.objectToPage, second.objectToPage) ||
        HasClipMask(first) || HasClipMask(second) ||
        first.visible != second.visible || !SameBounds(first.bounds, second.bounds) ||
        !SameGeometry(first.path, second.path)) return false;
    return (IsFillOnlyPath(first) && IsStrokeOnlyPath(second)) ||
        (IsStrokeOnlyPath(first) && IsFillOnlyPath(second));
}

void MergePathPair(AiNeutralNode& first, const AiNeutralNode& second) {
    if (second.style.fillEnabled) {
        first.style.fillEnabled = true;
        first.style.fillColor = second.style.fillColor;
        first.style.fillMode = second.style.fillMode;
    }
    if (second.style.strokeEnabled) {
        first.style.strokeEnabled = true;
        first.style.strokeColor = second.style.strokeColor;
        first.style.strokeWidth = second.style.strokeWidth;
    }
    first.provenance.paintOrder = std::min(
        first.provenance.paintOrder, second.provenance.paintOrder);
    first.provenance.contributingObjectIds.insert(
        first.provenance.contributingObjectIds.end(),
        second.provenance.contributingObjectIds.begin(),
        second.provenance.contributingObjectIds.end());
}

bool IsEmptyGroup(const AiNeutralNode& node) noexcept {
    return node.kind == AiNeutralNodeKind::Group && node.children.empty() &&
        node.path.Empty() && node.textRuns.empty() && node.image.key.empty() &&
        !node.style.fillEnabled && !node.style.strokeEnabled && !node.style.gradient &&
        !HasClipMask(node) && !node.localRasterFallback;
}

void NormalizeSiblings(std::vector<AiNeutralNode>& nodes, AiNeutralPageStats& stats) {
    for (auto& node : nodes) NormalizeSiblings(node.children, stats);

    std::stable_sort(nodes.begin(), nodes.end(), [](const AiNeutralNode& a, const AiNeutralNode& b) {
        return a.provenance.paintOrder < b.provenance.paintOrder;
    });

    const auto before = nodes.size();
    nodes.erase(std::remove_if(nodes.begin(), nodes.end(), [](const AiNeutralNode& node) {
        return IsEmptyGroup(node);
    }), nodes.end());
    stats.removedEmptyGroupCount += before - nodes.size();

    std::vector<AiNeutralNode> merged;
    merged.reserve(nodes.size());
    for (auto& node : nodes) {
        if (!merged.empty() && CanMergePathPair(merged.back(), node)) {
            MergePathPair(merged.back(), node);
            ++stats.mergedDuplicatePathCount;
            continue;
        }
        merged.push_back(std::move(node));
    }
    nodes = std::move(merged);
}

std::size_t CountNodes(const std::vector<AiNeutralNode>& nodes) noexcept {
    std::size_t count = 0;
    for (const auto& node : nodes) count += 1u + CountNodes(node.children);
    return count;
}

std::size_t CountFallbacks(const std::vector<AiNeutralNode>& nodes) noexcept {
    std::size_t count = 0;
    for (const auto& node : nodes) {
        if (node.localRasterFallback) ++count;
        count += CountFallbacks(node.children);
    }
    return count;
}

} // namespace

void AiNeutralNormalizer::Normalize(AiNeutralPage& page) {
    page.stats.removedEmptyGroupCount = 0;
    page.stats.mergedDuplicatePathCount = 0;
    NormalizeSiblings(page.roots, page.stats);
    page.stats.normalizedObjectCount = CountNodes(page.roots);
    page.stats.localFallbackCount = CountFallbacks(page.roots);
}

} // namespace qiewer::aiedit
