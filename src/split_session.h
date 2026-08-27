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

class SplitSession {
public:
    void Reset(const SplitDetectionResult& result);
    void ReplaceDetection(const SplitDetectionResult& result, bool pushUndo);

    const SplitDetectionResult& Detection() const noexcept { return detection_; }
    const std::vector<SplitBoundary>& Boundaries() const noexcept { return detection_.boundaries; }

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
    void Normalize();

    SplitDetectionResult detection_{};
    bool manualEdited_ = false;
    std::vector<Snapshot> undo_;
};

}  // namespace fasticc
