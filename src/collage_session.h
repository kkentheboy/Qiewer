#pragma once

#include "collage_layout.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace fasticc {

// Single writable authority for Collage mode state (items, style, active
// slice tree / variants, selection, per-item pan, divider weights, and Undo).
class CollageSession {
public:
    void Reset(std::vector<CollageSourceItem> items, CollageLayoutKind initialKind = CollageLayoutKind::Smart);
    void Clear();

    std::uint64_t AllocateItemId() noexcept { return ++nextItemId_; }

    const std::vector<CollageSourceItem>& Items() const noexcept { return items_; }
    std::size_t ItemCount() const noexcept { return items_.size(); }
    const CollageStyleOptions& Style() const noexcept { return style_; }
    const CollageLayoutResult& CurrentLayout() const noexcept { return activeLayout_; }

    std::size_t SmartVariantCount() const noexcept { return smartCandidates_.size(); }
    std::size_t ActiveSmartVariantIndex() const noexcept { return activeVariantIndex_; }

    std::optional<std::size_t> SelectedItem() const noexcept;
    void SelectItem(std::optional<std::size_t> index) noexcept;

    bool CanUndo() const noexcept { return !undo_.empty(); }
    bool Undo();

    bool AddItems(std::vector<CollageSourceItem> newItems, bool pushUndo = true);
    bool UpdateItemDimensions(std::uint64_t itemId, std::uint32_t width, std::uint32_t height, bool failed);
    bool RemoveItem(std::size_t index);
    bool SwapItems(std::size_t first, std::size_t second);
    bool MoveItem(std::size_t index, int delta);

    bool SetLayoutKind(CollageLayoutKind kind);
    bool SetGridDimensions(int rows, int cols);
    bool ToggleGridSquareCells();
    bool ToggleGridFitMode();
    bool CycleSmartVariant();
    bool ToggleSmartAllowReorder();
    bool CycleGap();
    bool CycleBackground();
    bool SetCustomBackground(CollageColor color);
    bool SetTargetOutputWidth(int width, bool pushUndo = true);
    bool SetTargetOutputHeight(int height, bool pushUndo = true);
    bool ResetOutputSizeAuto();

    bool SetItemPan(std::size_t index, float panU, float panV, bool pushUndo);
    bool CommitItemPan(std::size_t index, float beforeU, float beforeV, float afterU, float afterV);
    bool ResetItemPan(std::size_t index);

    bool SetDividerWeights(
        const std::vector<std::size_t>& nodePath,
        std::size_t splitIndex,
        float firstWeight,
        float secondWeight,
        bool pushUndo);
    bool CommitDividerDrag(
        const std::vector<std::size_t>& nodePath,
        std::size_t splitIndex,
        float beforeFirst,
        float beforeSecond,
        float afterFirst,
        float afterSecond);

private:
    struct Snapshot {
        std::vector<CollageSourceItem> items;
        CollageStyleOptions style;
        std::size_t activeVariantIndex = 0u;
        std::optional<CollageSliceNode> manualTreeOverride;
        std::wstring manualVariantLabel;
    };

    void PushUndo();
    void RebuildLayout(bool preserveManualTree = false);
    static CollageSliceNode* ResolveNodeByPath(CollageSliceNode& root, const std::vector<std::size_t>& path) noexcept;
    static void SwapLeafIndices(CollageSliceNode& node, int first, int second) noexcept;

    std::uint64_t nextItemId_ = 0u;
    std::vector<CollageSourceItem> items_;
    CollageStyleOptions style_{};
    std::vector<CollageLayoutResult> smartCandidates_;
    std::size_t activeVariantIndex_ = 0u;
    std::optional<CollageSliceNode> manualTreeOverride_;
    std::wstring manualVariantLabel_;
    CollageLayoutResult activeLayout_{};
    std::optional<std::size_t> selectedItem_;
    std::vector<Snapshot> undo_;
};

}  // namespace fasticc
