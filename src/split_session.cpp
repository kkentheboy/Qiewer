#include "split_session.h"

#include <algorithm>
#include <limits>

namespace fasticc {
namespace {

bool BoundaryLess(const SplitBoundary& a, const SplitBoundary& b) noexcept {
    if (a.orientation != b.orientation) {
        return static_cast<int>(a.orientation) < static_cast<int>(b.orientation);
    }
    if (a.start != b.start) return a.start < b.start;
    return a.end < b.end;
}

std::vector<std::pair<int, int>> AxisSegments(
    int extent,
    SplitOrientation orientation,
    const std::vector<SplitBoundary>& boundaries) {
    std::vector<SplitBoundary> axis;
    axis.reserve(boundaries.size());
    for (const auto& boundary : boundaries) {
        if (boundary.orientation == orientation) axis.push_back(boundary);
    }
    std::sort(axis.begin(), axis.end(), BoundaryLess);
    std::vector<std::pair<int, int>> segments;
    int cursor = 0;
    for (const auto& boundary : axis) {
        const int start = std::clamp(std::min(boundary.start, boundary.end), 0, extent);
        const int end = std::clamp(std::max(boundary.start, boundary.end), 0, extent);
        if (start <= 0 && boundary.type == SplitBoundaryType::SeparatorBand) {
            cursor = std::max(cursor, end);
            continue;
        }
        if (end >= extent && boundary.type == SplitBoundaryType::SeparatorBand) {
            if (start > cursor) {
                segments.push_back({cursor, start});
            }
            cursor = extent;
            continue;
        }
        const int contentEnd = boundary.type == SplitBoundaryType::SeparatorBand ? start : boundary.Center();
        if (contentEnd > cursor) segments.push_back({cursor, contentEnd});
        cursor = boundary.type == SplitBoundaryType::SeparatorBand ? end : boundary.Center();
    }
    if (cursor < extent) segments.push_back({cursor, extent});
    return segments;
}

}  // namespace

std::vector<SplitRect> BuildSplitRects(
    std::uint32_t width,
    std::uint32_t height,
    const std::vector<SplitBoundary>& boundaries,
    int safetyInset) {
    const int w = static_cast<int>(std::min<std::uint32_t>(
        width, static_cast<std::uint32_t>(std::numeric_limits<int>::max())));
    const int h = static_cast<int>(std::min<std::uint32_t>(
        height, static_cast<std::uint32_t>(std::numeric_limits<int>::max())));
    if (w <= 0 || h <= 0) return {};

    const auto xs = AxisSegments(w, SplitOrientation::Vertical, boundaries);
    const auto ys = AxisSegments(h, SplitOrientation::Horizontal, boundaries);
    std::vector<SplitRect> rects;
    rects.reserve(xs.size() * ys.size());
    const int inset = std::max(0, safetyInset);
    for (const auto& y : ys) {
        for (const auto& x : xs) {
            SplitRect rect{x.first + inset, y.first + inset, x.second - inset, y.second - inset};
            if (rect.Width() > 0 && rect.Height() > 0) rects.push_back(rect);
        }
    }
    return rects;
}

void SplitSession::Reset(const SplitDetectionResult& result) {
    detection_ = result;
    manualEdited_ = false;
    undo_.clear();
    Normalize();
}

void SplitSession::ReplaceDetection(const SplitDetectionResult& result, bool pushUndo) {
    if (pushUndo) PushUndo();
    detection_ = result;
    manualEdited_ = false;
    Normalize();
}

void SplitSession::PushUndo() {
    if (undo_.size() >= 32u) undo_.erase(undo_.begin());
    undo_.push_back(Snapshot{detection_, manualEdited_});
}

bool SplitSession::Undo() {
    if (undo_.empty()) return false;
    Snapshot snapshot = std::move(undo_.back());
    undo_.pop_back();
    detection_ = std::move(snapshot.detection);
    manualEdited_ = snapshot.manualEdited;
    Normalize();
    return true;
}

bool SplitSession::AddBoundary(const SplitBoundary& boundary) {
    PushUndo();
    detection_.boundaries.push_back(boundary);
    manualEdited_ = true;
    Normalize();
    return true;
}

bool SplitSession::DeleteBoundary(std::size_t index) {
    if (index >= detection_.boundaries.size()) return false;
    PushUndo();
    detection_.boundaries.erase(detection_.boundaries.begin() + static_cast<std::ptrdiff_t>(index));
    manualEdited_ = true;
    Normalize();
    return true;
}

bool SplitSession::ReplaceBoundary(
    std::size_t index,
    const SplitBoundary& boundary,
    bool pushUndo,
    bool markManual) {
    if (index >= detection_.boundaries.size()) return false;
    if (SameSplitBoundary(detection_.boundaries[index], boundary)) return false;
    if (pushUndo) PushUndo();
    detection_.boundaries[index] = boundary;
    if (markManual) manualEdited_ = true;
    Normalize();
    return true;
}

bool SplitSession::CommitDraggedBoundary(
    std::size_t index,
    const SplitBoundary& before,
    const SplitBoundary& after) {
    if (index >= detection_.boundaries.size()) return false;
    detection_.boundaries[index] = before;
    if (SameSplitBoundary(before, after)) return false;
    PushUndo();
    detection_.boundaries[index] = after;
    manualEdited_ = true;
    Normalize();
    return true;
}

std::vector<SplitRect> SplitSession::PreviewRects() const {
    return BuildSplitRects(detection_.sourceWidth, detection_.sourceHeight,
        detection_.boundaries, 0);
}

std::vector<SplitRect> SplitSession::ExportRects(int safetyInset) const {
    return BuildSplitRects(detection_.sourceWidth, detection_.sourceHeight,
        detection_.boundaries, safetyInset);
}

void SplitSession::Normalize() {
    const int width = static_cast<int>(std::min<std::uint32_t>(
        detection_.sourceWidth, static_cast<std::uint32_t>(std::numeric_limits<int>::max())));
    const int height = static_cast<int>(std::min<std::uint32_t>(
        detection_.sourceHeight, static_cast<std::uint32_t>(std::numeric_limits<int>::max())));
    for (auto& boundary : detection_.boundaries) {
        const int extent = boundary.orientation == SplitOrientation::Horizontal ? height : width;
        const bool isOuterStart = boundary.start <= 0 && boundary.type == SplitBoundaryType::SeparatorBand;
        const bool isOuterEnd = boundary.end >= extent && boundary.type == SplitBoundaryType::SeparatorBand;
        if (!isOuterStart) boundary.start = std::clamp(boundary.start, 0, extent);
        if (!isOuterEnd) boundary.end = std::clamp(boundary.end, 0, extent);
        if (boundary.start > boundary.end) std::swap(boundary.start, boundary.end);
        if (boundary.type == SplitBoundaryType::DirectCut) boundary.end = boundary.start;
    }
    std::sort(detection_.boundaries.begin(), detection_.boundaries.end(), BoundaryLess);
    detection_.boundaries.erase(std::unique(
        detection_.boundaries.begin(), detection_.boundaries.end(), [](const SplitBoundary& a, const SplitBoundary& b) {
            return a.orientation == b.orientation && std::abs(a.Center() - b.Center()) <= 1;
        }), detection_.boundaries.end());

    const auto xs = AxisSegments(width, SplitOrientation::Vertical, detection_.boundaries);
    const auto ys = AxisSegments(height, SplitOrientation::Horizontal, detection_.boundaries);
    detection_.rows = std::max<int>(1, static_cast<int>(ys.size()));
    detection_.cols = std::max<int>(1, static_cast<int>(xs.size()));
    if (detection_.kind == SplitLayoutKind::Grid) return;
    if (ys.size() <= 1 && xs.size() <= 1) return;
    if (ys.size() > 1 && xs.size() > 1) detection_.kind = SplitLayoutKind::Grid;
    else if (xs.size() > 1) detection_.kind = SplitLayoutKind::WideImage;
    else detection_.kind = SplitLayoutKind::LongImage;
}

}  // namespace fasticc
