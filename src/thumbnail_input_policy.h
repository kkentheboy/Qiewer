#pragma once

#include <algorithm>
#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace fasticc {

enum class ThumbnailEscapeAction { StopSearch, ClearQuery, RevertDraft, CloseWall };

// Derived UI state only. The caller retains the scan ticket, filter and pane owners.
inline ThumbnailEscapeAction ThumbnailEscapeDecision(
    bool pending, bool appliedQuery, bool draftChanged) noexcept {
    if (pending) return ThumbnailEscapeAction::StopSearch;
    if (appliedQuery) return ThumbnailEscapeAction::ClearQuery;
    if (draftChanged) return ThumbnailEscapeAction::RevertDraft;
    return ThumbnailEscapeAction::CloseWall;
}

struct ThumbnailDeleteTarget {
    std::wstring path;
    std::wstring neighbor;
};

// Only an explicit single selection in the current filtered candidate order is
// eligible. Hover/current-image/transition paths are deliberately not inputs.
template<class SamePath, class LegalAsset>
std::optional<ThumbnailDeleteTarget> ResolveThumbnailDeleteTarget(
    const std::vector<std::wstring>& selection,
    const std::vector<std::wstring>& candidates,
    SamePath samePath, LegalAsset legalAsset) {
    if (selection.size() != 1u || !legalAsset(selection.front())) return std::nullopt;
    const auto selected = std::find_if(candidates.begin(), candidates.end(),
        [&](const auto& path) { return samePath(path, selection.front()); });
    if (selected == candidates.end()) return std::nullopt;
    ThumbnailDeleteTarget result{*selected, {}};
    for (auto next = selected + 1; next != candidates.end(); ++next) {
        if (legalAsset(*next)) { result.neighbor = *next; break; }
    }
    if (result.neighbor.empty()) {
        auto previous = selected;
        while (previous != candidates.begin()) {
            --previous;
            if (legalAsset(*previous)) { result.neighbor = *previous; break; }
        }
    }
    return result;
}

// C4 Stateless Mechanics shared between Normal thumbnail browser and Compare empty picker:

inline std::size_t CalculateVisibleThumbnailPrefetchEnd(
    std::size_t totalItems,
    std::size_t firstItem,
    std::size_t visibleCapacity,
    int columns) noexcept {
    const std::size_t cols = columns > 0 ? static_cast<std::size_t>(columns) : 0u;
    return std::min(totalItems, firstItem + visibleCapacity + cols);
}

template<class PathResolver>
std::vector<std::wstring> CollectVisibleThumbnailPaths(
    std::size_t firstItem,
    std::size_t lastItem,
    std::size_t folderCount,
    std::size_t candidateCount,
    PathResolver&& resolvePath) {
    std::vector<std::wstring> paths;
    if (lastItem > firstItem) {
        paths.reserve(lastItem - firstItem);
    }
    for (std::size_t item = firstItem; item < lastItem; ++item) {
        if (item < folderCount) continue;
        const std::size_t ordinal = item - folderCount;
        if (ordinal >= candidateCount) break;
        std::wstring path = resolvePath(ordinal);
        if (!path.empty()) {
            paths.push_back(std::move(path));
        }
    }
    return paths;
}

template<class CellRectFn, class PointInsideFn>
std::optional<std::size_t> ThumbnailItemAtPoint(
    std::size_t firstItem,
    std::size_t visibleCapacity,
    std::size_t totalItems,
    float x, float y,
    CellRectFn&& cellRect,
    PointInsideFn&& isPointInside) {
    const std::size_t lastItem = std::min(totalItems, firstItem + visibleCapacity);
    for (std::size_t item = firstItem, visible = 0u; item < lastItem; ++item, ++visible) {
        if (isPointInside(cellRect(visible), x, y)) {
            return item;
        }
    }
    return std::nullopt;
}

enum class ThumbnailSelectionGesture {
    Single,
    Toggle,
    Extend
};

inline ThumbnailSelectionGesture ThumbnailGestureFromModifiers(bool ctrl, bool shift) noexcept {
    if (shift) return ThumbnailSelectionGesture::Extend;
    if (ctrl) return ThumbnailSelectionGesture::Toggle;
    return ThumbnailSelectionGesture::Single;
}

template<class ResolvePath, class SamePath>
void ApplyThumbnailSelection(
    std::vector<std::wstring>& selection,
    std::optional<std::size_t>& anchor,
    ThumbnailSelectionGesture gesture,
    std::size_t item,
    ResolvePath&& resolvePath,
    SamePath&& samePath) {
    const auto path = resolvePath(item);
    if (!path) return;

    switch (gesture) {
    case ThumbnailSelectionGesture::Single: {
        selection.assign(1u, *path);
        anchor = item;
        break;
    }
    case ThumbnailSelectionGesture::Toggle: {
        const auto found = std::find_if(selection.begin(), selection.end(),
            [&](const std::wstring& selected) { return samePath(selected, *path); });
        if (found == selection.end()) {
            selection.push_back(*path);
        } else {
            selection.erase(found);
        }
        anchor = item;
        break;
    }
    case ThumbnailSelectionGesture::Extend: {
        if (!anchor) {
            selection.assign(1u, *path);
            anchor = item;
            break;
        }
        const std::size_t first = std::min(*anchor, item);
        const std::size_t last = std::max(*anchor, item);
        selection.clear();
        for (std::size_t candidate = first; candidate <= last; ++candidate) {
            if (const auto candidatePath = resolvePath(candidate)) {
                selection.push_back(*candidatePath);
            }
            if (candidate == std::numeric_limits<std::size_t>::max()) break;
        }
        break;
    }
    }
}

enum class ThumbnailChromeHitAction {
    None,
    SidebarToggle,
    Back,
    Forward,
    Refresh,
    SearchClear,
    SearchRecursiveToggle,
    SearchButton,
    SearchField,
    QuickTimeButton,
    QuickSizeButton,
    QuickResButton,
    FilterButton,
    FilterReset,
    SortButton,
    SortAscending,
    SortDescending,
    QuickFilterPanel,
    FilterPanel,
    SortPanel,
    ClosePopups,
    SimilarityToggle,
    CompareButton,
    CollageButton,
    SizeLarge,
    SizeMedium,
    SizeSmall,
    Sidebar,
    TopBarConsumed
};

struct ThumbnailChromeHitState {
    bool hasDraftQuery = false;
    bool filterExpanded = false;
    bool sortExpanded = false;
    bool sidebarVisible = false;
    bool hasActiveFilters = false;
    bool quickFilterExpanded = false;
};

template<class ChromeLayout, class RectHitTest>
ThumbnailChromeHitAction HandleThumbnailChromeClick(
    const ChromeLayout& chrome,
    float /*x*/, float /*y*/,
    const ThumbnailChromeHitState& state,
    RectHitTest&& hit) {
    if (hit(chrome.sidebarToggle)) return ThumbnailChromeHitAction::SidebarToggle;
    if (hit(chrome.backButton)) return ThumbnailChromeHitAction::Back;
    if (hit(chrome.forwardButton)) return ThumbnailChromeHitAction::Forward;
    if (hit(chrome.refreshButton)) return ThumbnailChromeHitAction::Refresh;
    if (state.hasDraftQuery && hit(chrome.searchClearButton)) return ThumbnailChromeHitAction::SearchClear;
    if (hit(chrome.searchRecursiveToggle)) return ThumbnailChromeHitAction::SearchRecursiveToggle;
    if (hit(chrome.searchButton)) return ThumbnailChromeHitAction::SearchButton;
    if (hit(chrome.searchField)) return ThumbnailChromeHitAction::SearchField;
    if (hit(chrome.quickTimeButton)) return ThumbnailChromeHitAction::QuickTimeButton;
    if (hit(chrome.quickSizeButton)) return ThumbnailChromeHitAction::QuickSizeButton;
    if (hit(chrome.quickResButton)) return ThumbnailChromeHitAction::QuickResButton;
    if (hit(chrome.filterButton)) return ThumbnailChromeHitAction::FilterButton;
    if (state.hasActiveFilters && hit(chrome.filterResetButton)) return ThumbnailChromeHitAction::FilterReset;
    if (hit(chrome.sortButton)) return ThumbnailChromeHitAction::SortButton;
    if (hit(chrome.sortAscendingButton)) return ThumbnailChromeHitAction::SortAscending;
    if (hit(chrome.sortDescendingButton)) return ThumbnailChromeHitAction::SortDescending;
    if (state.filterExpanded && hit(chrome.popupPanel)) return ThumbnailChromeHitAction::FilterPanel;
    if (state.sortExpanded && hit(chrome.popupPanel)) return ThumbnailChromeHitAction::SortPanel;
    if (state.quickFilterExpanded && hit(chrome.popupPanel)) return ThumbnailChromeHitAction::QuickFilterPanel;
    if (state.filterExpanded || state.sortExpanded || state.quickFilterExpanded) return ThumbnailChromeHitAction::ClosePopups;
    if (hit(chrome.similarityButton)) return ThumbnailChromeHitAction::SimilarityToggle;
    if (hit(chrome.compareButton)) return ThumbnailChromeHitAction::CompareButton;
    if (hit(chrome.collageButton)) return ThumbnailChromeHitAction::CollageButton;
    if (hit(chrome.sizeLargeButton)) return ThumbnailChromeHitAction::SizeLarge;
    if (hit(chrome.sizeMediumButton)) return ThumbnailChromeHitAction::SizeMedium;
    if (hit(chrome.sizeSmallButton)) return ThumbnailChromeHitAction::SizeSmall;
    if (state.sidebarVisible && hit(chrome.sidebar)) return ThumbnailChromeHitAction::Sidebar;
    if (hit(chrome.topBar)) return ThumbnailChromeHitAction::TopBarConsumed;
    return ThumbnailChromeHitAction::None;
}

} // namespace fasticc
