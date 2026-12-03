#include "collage_session.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace fasticc {
namespace {

constexpr std::size_t kMaxCollageUndoDepth = 32u;
constexpr std::array<int, 4> kGapPresets = {0, 8, 12, 24};

}  // namespace

void CollageSession::Reset(std::vector<CollageSourceItem> items, CollageLayoutKind initialKind) {
    items_.clear();
    undo_.clear();
    manualTreeOverride_.reset();
    manualVariantLabel_.clear();
    activeVariantIndex_ = 0u;
    selectedItem_.reset();
    style_ = CollageStyleOptions{};
    style_.kind = initialKind;
    style_.gridAutoDimensions = true;

    for (auto& item : items) {
        if (item.id == 0u) item.id = AllocateItemId();
        items_.push_back(std::move(item));
    }
    RebuildLayout(false);
}

void CollageSession::Clear() {
    items_.clear();
    undo_.clear();
    smartCandidates_.clear();
    manualTreeOverride_.reset();
    manualVariantLabel_.clear();
    activeVariantIndex_ = 0u;
    selectedItem_.reset();
    activeLayout_ = CollageLayoutResult{};
}

std::optional<std::size_t> CollageSession::SelectedItem() const noexcept {
    if (selectedItem_ && *selectedItem_ < items_.size()) return selectedItem_;
    return std::nullopt;
}

void CollageSession::SelectItem(std::optional<std::size_t> index) noexcept {
    if (index && *index < items_.size()) selectedItem_ = index;
    else selectedItem_.reset();
}

void CollageSession::PushUndo() {
    if (undo_.size() >= kMaxCollageUndoDepth) {
        undo_.erase(undo_.begin());
    }
    undo_.push_back(Snapshot{items_, style_, activeVariantIndex_, manualTreeOverride_, manualVariantLabel_});
}

bool CollageSession::Undo() {
    if (undo_.empty()) return false;
    Snapshot snap = std::move(undo_.back());
    undo_.pop_back();
    items_ = std::move(snap.items);
    style_ = snap.style;
    activeVariantIndex_ = snap.activeVariantIndex;
    manualTreeOverride_ = std::move(snap.manualTreeOverride);
    manualVariantLabel_ = std::move(snap.manualVariantLabel);
    if (selectedItem_ && *selectedItem_ >= items_.size()) selectedItem_.reset();
    RebuildLayout(manualTreeOverride_.has_value());
    return true;
}

bool CollageSession::AddItems(std::vector<CollageSourceItem> newItems, bool pushUndo) {
    if (newItems.empty()) return false;
    if (pushUndo && !items_.empty()) PushUndo();
    for (auto& item : newItems) {
        if (item.id == 0u) item.id = AllocateItemId();
        items_.push_back(std::move(item));
    }
    manualTreeOverride_.reset();
    manualVariantLabel_.clear();
    activeVariantIndex_ = 0u;
    RebuildLayout(false);
    return true;
}

bool CollageSession::UpdateItemDimensions(
    std::uint64_t itemId,
    std::uint32_t width,
    std::uint32_t height,
    bool failed) {
    for (auto& item : items_) {
        if (item.id != itemId) continue;
        const bool changed = item.width != width || item.height != height ||
            item.dimensionsReady != true || item.loadFailed != failed;
        if (!changed) return false;
        item.width = width;
        item.height = height;
        item.dimensionsReady = true;
        item.loadFailed = failed;
        RebuildLayout(manualTreeOverride_.has_value());
        return true;
    }
    return false;
}

bool CollageSession::RemoveItem(std::size_t index) {
    if (index >= items_.size()) return false;
    PushUndo();
    items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(index));
    if (selectedItem_) {
        if (items_.empty()) selectedItem_.reset();
        else if (*selectedItem_ >= items_.size()) selectedItem_ = items_.size() - 1u;
    }
    manualTreeOverride_.reset();
    manualVariantLabel_.clear();
    activeVariantIndex_ = 0u;
    RebuildLayout(false);
    return true;
}

void CollageSession::SwapLeafIndices(CollageSliceNode& node, int first, int second) noexcept {
    if (node.axis == CollageSliceSplitAxis::None) {
        if (node.itemIndex == first) node.itemIndex = second;
        else if (node.itemIndex == second) node.itemIndex = first;
        return;
    }
    for (auto& child : node.children) {
        SwapLeafIndices(child, first, second);
    }
}

bool CollageSession::SwapItems(std::size_t first, std::size_t second) {
    if (first >= items_.size() || second >= items_.size() || first == second) return false;
    PushUndo();
    if (style_.kind == CollageLayoutKind::Smart && !manualTreeOverride_ && activeLayout_.Valid()) {
        manualTreeOverride_ = activeLayout_.root;
        manualVariantLabel_ = activeLayout_.variantLabel;
    }
    std::swap(items_[first], items_[second]);
    if (selectedItem_ == first) selectedItem_ = second;
    else if (selectedItem_ == second) selectedItem_ = first;
    RebuildLayout(style_.kind == CollageLayoutKind::Smart && manualTreeOverride_.has_value());
    return true;
}

bool CollageSession::MoveItem(std::size_t index, int delta) {
    if (index >= items_.size() || delta == 0) return false;
    const std::ptrdiff_t target = static_cast<std::ptrdiff_t>(index) + static_cast<std::ptrdiff_t>(delta);
    if (target < 0 || static_cast<std::size_t>(target) >= items_.size()) return false;
    return SwapItems(index, static_cast<std::size_t>(target));
}

bool CollageSession::SetLayoutKind(CollageLayoutKind kind) {
    if (style_.kind == kind) return false;
    PushUndo();
    style_.kind = kind;
    style_.outputSizeLock = CollageOutputSizeLock::Auto;
    style_.targetOutputWidth = 0;
    style_.targetOutputHeight = 0;
    manualTreeOverride_.reset();
    manualVariantLabel_.clear();
    activeVariantIndex_ = 0u;
    RebuildLayout(false);
    return true;
}

bool CollageSession::SetGridDimensions(int rows, int cols) {
    rows = std::clamp(rows, 1, kCollageMaxGridAxis);
    cols = std::clamp(cols, 1, kCollageMaxGridAxis);
    if (style_.kind == CollageLayoutKind::Grid && !style_.gridAutoDimensions &&
        style_.gridRows == rows && style_.gridCols == cols) {
        return false;
    }
    PushUndo();
    style_.kind = CollageLayoutKind::Grid;
    style_.gridAutoDimensions = false;
    style_.gridRows = rows;
    style_.gridCols = cols;
    manualTreeOverride_.reset();
    RebuildLayout(false);
    return true;
}

bool CollageSession::ToggleGridSquareCells() {
    PushUndo();
    style_.gridSquareCells = !style_.gridSquareCells;
    RebuildLayout(manualTreeOverride_.has_value());
    return true;
}

bool CollageSession::ToggleGridFitMode() {
    PushUndo();
    style_.gridFitMode = (style_.gridFitMode == CollageCellFitMode::Cover)
        ? CollageCellFitMode::Contain
        : CollageCellFitMode::Cover;
    RebuildLayout(manualTreeOverride_.has_value());
    return true;
}

bool CollageSession::CycleSmartVariant() {
    if (style_.kind != CollageLayoutKind::Smart || smartCandidates_.size() <= 1u) return false;
    PushUndo();
    manualTreeOverride_.reset();
    manualVariantLabel_.clear();
    activeVariantIndex_ = (activeVariantIndex_ + 1u) % smartCandidates_.size();
    RebuildLayout(false);
    return true;
}

bool CollageSession::ToggleSmartAllowReorder() {
    PushUndo();
    style_.smartAllowReorder = !style_.smartAllowReorder;
    manualTreeOverride_.reset();
    manualVariantLabel_.clear();
    activeVariantIndex_ = 0u;
    RebuildLayout(false);
    return true;
}

bool CollageSession::CycleGap() {
    PushUndo();
    std::size_t nextIdx = 0u;
    for (std::size_t i = 0u; i < kGapPresets.size(); ++i) {
        if (style_.gapPx == kGapPresets[i]) {
            nextIdx = (i + 1u) % kGapPresets.size();
            break;
        }
    }
    style_.gapPx = kGapPresets[nextIdx];
    style_.paddingPx = style_.gapPx;
    RebuildLayout(manualTreeOverride_.has_value());
    return true;
}

bool CollageSession::CycleBackground() {
    PushUndo();
    switch (style_.backgroundKind) {
        case CollageBackgroundKind::White:
            style_.backgroundKind = CollageBackgroundKind::Black;
            break;
        case CollageBackgroundKind::Black:
            style_.backgroundKind = CollageBackgroundKind::Transparent;
            break;
        case CollageBackgroundKind::Transparent:
        case CollageBackgroundKind::Custom:
            style_.backgroundKind = CollageBackgroundKind::White;
            break;
    }
    return true;
}

bool CollageSession::SetCustomBackground(CollageColor color) {
    PushUndo();
    style_.backgroundKind = CollageBackgroundKind::Custom;
    style_.customBackground = CollageColor{color.r, color.g, color.b, 255u};
    return true;
}

bool CollageSession::SetTargetOutputWidth(int width, bool pushUndo) {
    width = std::clamp(width, 64, static_cast<int>(kCollageMaxOutputEdge));
    if (style_.outputSizeLock == CollageOutputSizeLock::Width && style_.targetOutputWidth == width) {
        return false;
    }
    if (pushUndo) PushUndo();
    style_.outputSizeLock = CollageOutputSizeLock::Width;
    style_.targetOutputWidth = width;
    style_.targetOutputHeight = 0;
    RebuildLayout(style_.kind == CollageLayoutKind::Smart && manualTreeOverride_.has_value());
    return true;
}

bool CollageSession::SetTargetOutputHeight(int height, bool pushUndo) {
    height = std::clamp(height, 64, static_cast<int>(kCollageMaxOutputEdge));
    if (style_.outputSizeLock == CollageOutputSizeLock::Height && style_.targetOutputHeight == height) {
        return false;
    }
    if (pushUndo) PushUndo();
    style_.outputSizeLock = CollageOutputSizeLock::Height;
    style_.targetOutputHeight = height;
    style_.targetOutputWidth = 0;
    RebuildLayout(style_.kind == CollageLayoutKind::Smart && manualTreeOverride_.has_value());
    return true;
}

bool CollageSession::ResetOutputSizeAuto() {
    if (style_.outputSizeLock == CollageOutputSizeLock::Auto &&
        style_.targetOutputWidth == 0 && style_.targetOutputHeight == 0) {
        return false;
    }
    PushUndo();
    style_.outputSizeLock = CollageOutputSizeLock::Auto;
    style_.targetOutputWidth = 0;
    style_.targetOutputHeight = 0;
    RebuildLayout(style_.kind == CollageLayoutKind::Smart && manualTreeOverride_.has_value());
    return true;
}

bool CollageSession::SetItemPan(std::size_t index, float panU, float panV, bool pushUndo) {
    if (index >= items_.size()) return false;
    panU = std::clamp(panU, 0.0f, 1.0f);
    panV = std::clamp(panV, 0.0f, 1.0f);
    if (std::abs(items_[index].panU - panU) < 1e-4f && std::abs(items_[index].panV - panV) < 1e-4f) {
        return false;
    }
    if (pushUndo) PushUndo();
    items_[index].panU = panU;
    items_[index].panV = panV;
    RebuildLayout(manualTreeOverride_.has_value());
    return true;
}

bool CollageSession::CommitItemPan(
    std::size_t index,
    float beforeU,
    float beforeV,
    float afterU,
    float afterV) {
    if (index >= items_.size()) return false;
    beforeU = std::clamp(beforeU, 0.0f, 1.0f);
    beforeV = std::clamp(beforeV, 0.0f, 1.0f);
    afterU = std::clamp(afterU, 0.0f, 1.0f);
    afterV = std::clamp(afterV, 0.0f, 1.0f);
    if (std::abs(beforeU - afterU) < 1e-4f && std::abs(beforeV - afterV) < 1e-4f) return false;
    items_[index].panU = beforeU;
    items_[index].panV = beforeV;
    PushUndo();
    items_[index].panU = afterU;
    items_[index].panV = afterV;
    RebuildLayout(manualTreeOverride_.has_value());
    return true;
}

bool CollageSession::ResetItemPan(std::size_t index) {
    return SetItemPan(index, 0.5f, 0.5f, true);
}

CollageSliceNode* CollageSession::ResolveNodeByPath(
    CollageSliceNode& root,
    const std::vector<std::size_t>& path) noexcept {
    CollageSliceNode* cur = &root;
    for (std::size_t idx : path) {
        if (idx >= cur->children.size()) return nullptr;
        cur = &cur->children[idx];
    }
    return cur;
}

bool CollageSession::SetDividerWeights(
    const std::vector<std::size_t>& nodePath,
    std::size_t splitIndex,
    float firstWeight,
    float secondWeight,
    bool pushUndo) {
    if (style_.kind != CollageLayoutKind::Smart || !activeLayout_.Valid()) return false;
    if (pushUndo) PushUndo();
    if (!manualTreeOverride_) {
        manualTreeOverride_ = activeLayout_.root;
        manualVariantLabel_ = activeLayout_.variantLabel;
    }
    CollageSliceNode* target = ResolveNodeByPath(*manualTreeOverride_, nodePath);
    if (!target || splitIndex + 1u >= target->weights.size()) return false;
    target->weights[splitIndex] = std::max(0.08f, firstWeight);
    target->weights[splitIndex + 1u] = std::max(0.08f, secondWeight);
    RebuildLayout(true);
    return true;
}

bool CollageSession::CommitDividerDrag(
    const std::vector<std::size_t>& nodePath,
    std::size_t splitIndex,
    float beforeFirst,
    float beforeSecond,
    float afterFirst,
    float afterSecond) {
    if (style_.kind != CollageLayoutKind::Smart || !activeLayout_.Valid()) return false;
    if (std::abs(beforeFirst - afterFirst) < 1e-4f && std::abs(beforeSecond - afterSecond) < 1e-4f) {
        return false;
    }
    if (!manualTreeOverride_) {
        manualTreeOverride_ = activeLayout_.root;
        manualVariantLabel_ = activeLayout_.variantLabel;
    }
    CollageSliceNode* target = ResolveNodeByPath(*manualTreeOverride_, nodePath);
    if (!target || splitIndex + 1u >= target->weights.size()) return false;
    target->weights[splitIndex] = std::max(0.08f, beforeFirst);
    target->weights[splitIndex + 1u] = std::max(0.08f, beforeSecond);
    PushUndo();
    target = ResolveNodeByPath(*manualTreeOverride_, nodePath);
    if (!target || splitIndex + 1u >= target->weights.size()) return false;
    target->weights[splitIndex] = std::max(0.08f, afterFirst);
    target->weights[splitIndex + 1u] = std::max(0.08f, afterSecond);
    RebuildLayout(true);
    return true;
}

void CollageSession::RebuildLayout(bool preserveManualTree) {
    if (items_.empty()) {
        smartCandidates_.clear();
        activeLayout_ = CollageLayoutResult{};
        return;
    }
    switch (style_.kind) {
        case CollageLayoutKind::LongImage:
            smartCandidates_.clear();
            activeLayout_ = BuildLongImageLayout(items_, style_);
            break;
        case CollageLayoutKind::WideImage:
            smartCandidates_.clear();
            activeLayout_ = BuildWideImageLayout(items_, style_);
            break;
        case CollageLayoutKind::Grid:
            smartCandidates_.clear();
            activeLayout_ = BuildGridCollageLayout(items_, style_);
            break;
        case CollageLayoutKind::Smart:
            smartCandidates_ = BuildSmartCollageCandidates(items_, style_);
            if (activeVariantIndex_ >= smartCandidates_.size()) activeVariantIndex_ = 0u;
            if (preserveManualTree && manualTreeOverride_) {
                activeLayout_ = ResolveSliceTreeLayout(
                    *manualTreeOverride_, items_, style_,
                    manualVariantLabel_.empty() ? L"自定义智能拼图" : manualVariantLabel_);
            } else if (!smartCandidates_.empty()) {
                activeLayout_ = smartCandidates_[activeVariantIndex_];
            } else {
                activeLayout_ = BuildGridCollageLayout(items_, style_);
            }
            break;
    }
}

}  // namespace fasticc
