#pragma once

#include "split_types.h"

#include <cstddef>
#include <optional>
#include <vector>

namespace fasticc {

std::vector<SplitRect> BuildSplitRects(
    std::uint32_t width,
    std::uint32_t height,
    const std::vector<SplitBoundary>& boundaries,
    int safetyInset = 0);

// True only for a valid, fully opaque, exactly black or white export rectangle.
bool IsSolidBlackOrWhiteSplitRect(const SplitImageView& image, const SplitRect& rect) noexcept;

SplitLayoutKind ResolveSplitLayoutKind(
    int effectiveRows,
    int effectiveCols,
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    std::optional<SplitLayoutKind> singleAxisFallback = std::nullopt) noexcept;

void NormalizeSplitDetectionResult(
    SplitDetectionResult& detection,
    std::optional<SplitLayoutKind> singleAxisFallback = std::nullopt);

class SplitSession {
public:
    void Reset(const SplitDetectionResult& result);
    void ReplaceDetection(const SplitDetectionResult& result, bool pushUndo);

    const SplitDetectionResult& Detection() const noexcept { return detection_; }
    const std::vector<SplitBoundary>& Boundaries() const noexcept { return detection_.boundaries; }

    // Explicit selection is owned here. Hover-based actions resolve a current
    // index in the UI and mutate geometry through this same session owner.
    std::optional<std::size_t> SelectedBoundary() const noexcept;
    bool HasSelectedBoundary() const noexcept { return SelectedBoundary().has_value(); }
    bool SelectBoundary(std::size_t index);
    void ClearSelection() noexcept { selectedBoundary_.reset(); }
    bool DeleteSelectedBoundary();

    bool ManualEdited() const noexcept { return manualEdited_; }

    bool CanUndo() const noexcept { return !undo_.empty(); }
    bool Undo();

    bool AddBoundary(const SplitBoundary& boundary);
    bool DeleteBoundary(std::size_t index);
    bool ReplaceBoundary(std::size_t index, const SplitBoundary& boundary, bool pushUndo, bool markManual = true);
    bool CommitDraggedBoundary(std::size_t index, const SplitBoundary& before, const SplitBoundary& after);

    std::vector<SplitRect> PreviewRects() const;
    std::vector<SplitRect> ExportRects(int safetyInset = 1) const;

private:
    struct Snapshot {
        SplitDetectionResult detection;
        bool manualEdited = false;
    };

    void PushUndo();
    std::optional<SplitBoundary> SelectedBoundaryValue() const noexcept;
    void Normalize(std::optional<SplitBoundary> selectionHint, bool allowMergedSelection);

    SplitDetectionResult detection_{};
    bool manualEdited_ = false;
    std::optional<std::size_t> selectedBoundary_;
    std::vector<Snapshot> undo_;
};

}  // namespace fasticc
