#pragma once

#include <algorithm>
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

} // namespace fasticc
