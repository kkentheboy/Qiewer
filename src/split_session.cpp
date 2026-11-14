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

bool SameBoundaryLine(const SplitBoundary& a, const SplitBoundary& b) noexcept {
    if (a.orientation != b.orientation) return false;
    const long long difference = static_cast<long long>(a.Center()) -
        static_cast<long long>(b.Center());
    return difference >= -1 && difference <= 1;
}

void NormalizeBoundary(SplitBoundary& boundary, int width, int height) noexcept {
    const int extent = boundary.orientation == SplitOrientation::Horizontal ? height : width;
    if (boundary.type == SplitBoundaryType::DirectCut) {
        const int clamped = extent > 1 ? std::clamp(boundary.start, 1, extent - 1) : 0;
        boundary.start = clamped;
        boundary.end = clamped;
        return;
    }
    const bool isOuterStart = boundary.start <= 0 && boundary.type == SplitBoundaryType::SeparatorBand;
    const bool isOuterEnd = boundary.end >= extent && boundary.type == SplitBoundaryType::SeparatorBand;
    if (!isOuterStart) boundary.start = std::clamp(boundary.start, 0, extent);
    if (!isOuterEnd) boundary.end = std::clamp(boundary.end, 0, extent);
    if (boundary.start > boundary.end) std::swap(boundary.start, boundary.end);
}

bool BoundaryCanSplitAxis(const SplitBoundary& boundary, int width, int height) noexcept {
    const int extent = boundary.orientation == SplitOrientation::Horizontal ? height : width;
    if (extent <= 1) return false;
    if (boundary.type == SplitBoundaryType::DirectCut) {
        return boundary.start > 0 && boundary.start < extent;
    }
    return !(boundary.start <= 0 && boundary.end >= extent);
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

bool IsSolidBlackOrWhiteSplitRect(const SplitImageView& image, const SplitRect& rect) noexcept {
    if (!image.bgra || image.width == 0u || image.height == 0u ||
        static_cast<std::uint64_t>(image.width) * 4u > image.stride ||
        rect.left < 0 || rect.top < 0 || rect.right <= rect.left || rect.bottom <= rect.top ||
        static_cast<std::uint64_t>(rect.right) > image.width ||
        static_cast<std::uint64_t>(rect.bottom) > image.height ||
        static_cast<std::uint64_t>(image.stride) * image.height > SIZE_MAX) return false;
    const auto* first = image.bgra + static_cast<std::size_t>(rect.top) * image.stride +
        static_cast<std::size_t>(rect.left) * 4u;
    const std::uint8_t value = first[0];
    if ((value != 0u && value != 255u) || first[1] != value || first[2] != value || first[3] != 255u) return false;
    for (int y = rect.top; y < rect.bottom; ++y) {
        const auto* pixel = image.bgra + static_cast<std::size_t>(y) * image.stride +
            static_cast<std::size_t>(rect.left) * 4u;
        for (int x = rect.left; x < rect.right; ++x, pixel += 4u) {
            if (pixel[0] != value || pixel[1] != value || pixel[2] != value || pixel[3] != 255u) return false;
        }
    }
    return true;
}

void SplitSession::Reset(const SplitDetectionResult& result) {
    detection_ = result;
    manualEdited_ = false;
    selectedBoundary_.reset();
    undo_.clear();
    Normalize(std::nullopt, false);
}

void SplitSession::ReplaceDetection(const SplitDetectionResult& result, bool pushUndo) {
    if (pushUndo) PushUndo();
    detection_ = result;
    manualEdited_ = false;
    // A redetection is a new set of boundary identities.  Even if one line
    // happens to have the same coordinates, the previous explicit selection
    // must not silently transfer to it.
    selectedBoundary_.reset();
    Normalize(std::nullopt, false);
}

std::optional<std::size_t> SplitSession::SelectedBoundary() const noexcept {
    if (!selectedBoundary_ || *selectedBoundary_ >= detection_.boundaries.size()) return std::nullopt;
    return selectedBoundary_;
}

bool SplitSession::SelectBoundary(std::size_t index) {
    if (index >= detection_.boundaries.size()) {
        selectedBoundary_.reset();
        return false;
    }
    selectedBoundary_ = index;
    return true;
}

bool SplitSession::DeleteSelectedBoundary() {
    const auto selected = SelectedBoundary();
    if (!selected) return false;
    return DeleteBoundary(*selected);
}

void SplitSession::PushUndo() {
    if (undo_.size() >= 32u) undo_.erase(undo_.begin());
    undo_.push_back(Snapshot{detection_, manualEdited_});
}

bool SplitSession::Undo() {
    if (undo_.empty()) return false;
    const auto selectionHint = SelectedBoundaryValue();
    Snapshot snapshot = std::move(undo_.back());
    undo_.pop_back();
    detection_ = std::move(snapshot.detection);
    manualEdited_ = snapshot.manualEdited;
    // A historical snapshot must not fuzzy-match a neighboring line that was
    // never part of that snapshot.
    Normalize(selectionHint, false);
    return true;
}

bool SplitSession::AddBoundary(const SplitBoundary& boundary) {
    const auto selectionHint = SelectedBoundaryValue();
    PushUndo();
    detection_.boundaries.push_back(boundary);
    manualEdited_ = true;
    Normalize(selectionHint, true);
    return true;
}

bool SplitSession::DeleteBoundary(std::size_t index) {
    if (index >= detection_.boundaries.size()) return false;
    const auto selected = SelectedBoundary();
    const auto selectionHint = selected && *selected != index
        ? SelectedBoundaryValue() : std::nullopt;
    PushUndo();
    detection_.boundaries.erase(detection_.boundaries.begin() + static_cast<std::ptrdiff_t>(index));
    manualEdited_ = true;
    Normalize(selectionHint, true);
    return true;
}

bool SplitSession::ReplaceBoundary(
    std::size_t index,
    const SplitBoundary& boundary,
    bool pushUndo,
    bool markManual) {
    if (index >= detection_.boundaries.size()) return false;
    if (SameSplitBoundary(detection_.boundaries[index], boundary)) return false;
    const auto selected = SelectedBoundary();
    const bool replacingSelection = selected && *selected == index;
    const auto selectionHint = replacingSelection
        ? std::optional<SplitBoundary>(boundary) : SelectedBoundaryValue();
    if (pushUndo) PushUndo();
    detection_.boundaries[index] = boundary;
    if (markManual) manualEdited_ = true;
    Normalize(selectionHint, true);
    return true;
}

bool SplitSession::CommitDraggedBoundary(
    std::size_t index,
    const SplitBoundary& before,
    const SplitBoundary& after) {
    if (index >= detection_.boundaries.size()) return false;
    const auto selected = SelectedBoundary();
    const bool replacingSelection = selected && *selected == index;
    const auto selectionHint = replacingSelection
        ? std::optional<SplitBoundary>(after) : SelectedBoundaryValue();
    detection_.boundaries[index] = before;
    if (SameSplitBoundary(before, after)) return false;
    PushUndo();
    detection_.boundaries[index] = after;
    manualEdited_ = true;
    Normalize(selectionHint, true);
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

std::optional<SplitBoundary> SplitSession::SelectedBoundaryValue() const noexcept {
    const auto selected = SelectedBoundary();
    if (!selected) return std::nullopt;
    return detection_.boundaries[*selected];
}

SplitLayoutKind ResolveSplitLayoutKind(
    int effectiveRows,
    int effectiveCols,
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    std::optional<SplitLayoutKind> singleAxisFallback) noexcept {
    if (effectiveRows > 1 && effectiveCols > 1) return SplitLayoutKind::Grid;
    if (effectiveRows > 1) return SplitLayoutKind::LongImage;
    if (effectiveCols > 1) return SplitLayoutKind::WideImage;
    if (singleAxisFallback && *singleAxisFallback != SplitLayoutKind::Grid) {
        return *singleAxisFallback;
    }
    return sourceWidth > sourceHeight ? SplitLayoutKind::WideImage : SplitLayoutKind::LongImage;
}

void NormalizeSplitDetectionResult(
    SplitDetectionResult& detection,
    std::optional<SplitLayoutKind> singleAxisFallback) {
    const int width = static_cast<int>(std::min<std::uint32_t>(
        detection.sourceWidth, static_cast<std::uint32_t>(std::numeric_limits<int>::max())));
    const int height = static_cast<int>(std::min<std::uint32_t>(
        detection.sourceHeight, static_cast<std::uint32_t>(std::numeric_limits<int>::max())));
    for (auto& boundary : detection.boundaries) {
        NormalizeBoundary(boundary, width, height);
    }
    detection.boundaries.erase(
        std::remove_if(detection.boundaries.begin(), detection.boundaries.end(),
            [width, height](const SplitBoundary& boundary) {
                return !BoundaryCanSplitAxis(boundary, width, height);
            }),
        detection.boundaries.end());
    std::sort(detection.boundaries.begin(), detection.boundaries.end(), BoundaryLess);
    detection.boundaries.erase(std::unique(
        detection.boundaries.begin(), detection.boundaries.end(), [](const SplitBoundary& a, const SplitBoundary& b) {
            return a.orientation == b.orientation && std::abs(a.Center() - b.Center()) <= 1;
        }), detection.boundaries.end());

    const auto xs = AxisSegments(width, SplitOrientation::Vertical, detection.boundaries);
    const auto ys = AxisSegments(height, SplitOrientation::Horizontal, detection.boundaries);
    detection.rows = std::max<int>(1, static_cast<int>(ys.size()));
    detection.cols = std::max<int>(1, static_cast<int>(xs.size()));
    detection.kind = ResolveSplitLayoutKind(
        detection.rows,
        detection.cols,
        detection.sourceWidth,
        detection.sourceHeight,
        singleAxisFallback);
}

void SplitSession::Normalize(std::optional<SplitBoundary> selectionHint, bool allowMergedSelection) {
    const int width = static_cast<int>(std::min<std::uint32_t>(
        detection_.sourceWidth, static_cast<std::uint32_t>(std::numeric_limits<int>::max())));
    const int height = static_cast<int>(std::min<std::uint32_t>(
        detection_.sourceHeight, static_cast<std::uint32_t>(std::numeric_limits<int>::max())));
    if (selectionHint) {
        NormalizeBoundary(*selectionHint, width, height);
        if (!BoundaryCanSplitAxis(*selectionHint, width, height)) {
            selectionHint.reset();
        }
    }
    NormalizeSplitDetectionResult(detection_, detection_.kind);

    selectedBoundary_.reset();
    if (selectionHint) {
        // Prefer the exact normalized boundary.  If normalization merged a
        // one-pixel-near duplicate, retain the same visual line instead of
        // leaving a stale index or selecting an unrelated boundary.
        for (std::size_t index = 0; index < detection_.boundaries.size(); ++index) {
            if (SameSplitBoundary(detection_.boundaries[index], *selectionHint)) {
                selectedBoundary_ = index;
                break;
            }
        }
        if (allowMergedSelection && !selectedBoundary_) {
            for (std::size_t index = 0; index < detection_.boundaries.size(); ++index) {
                if (SameBoundaryLine(detection_.boundaries[index], *selectionHint)) {
                    selectedBoundary_ = index;
                    break;
                }
            }
        }
    }
}

}  // namespace fasticc
