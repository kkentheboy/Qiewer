#pragma once

#include <string>
#include <algorithm>
#include <array>
#include <optional>
#include <utility>
#include <vector>

namespace fasticc {

struct CompareFamilyDescriptor {
    std::wstring familyKey;
    std::wstring variantKey;
    std::wstring variantLabel;
    int ordinal = -1;
    bool explicitVariant = false;

    bool valid() const noexcept { return !familyKey.empty(); }
};

// Derive a stable same-source family from a filename without treating ordinary
// dashes/underscores inside the base name as version separators.
// Strongest supported form: <base>__00_original / __01_v72 / ...
// Generic fallback: <base>_1, <base>_final, <base>_v2, <base>_edited, etc.
// variantLabel preserves the filename-facing version suffix for compare-pane UI.
// If the detected suffix is numeric only, it walks left to the previous field.
CompareFamilyDescriptor DescribeCompareFamilyPath(const std::wstring& path);

bool SameCompareFamily(const CompareFamilyDescriptor& a,
                       const CompareFamilyDescriptor& b) noexcept;

// Higher is better.  Used when moving to another family so the left/right
// comparison keeps the same semantic version whenever that version exists.
int CompareFamilyVariantMatchScore(const CompareFamilyDescriptor& desired,
                                   const CompareFamilyDescriptor& candidate) noexcept;

// Plan the three follower roles in order. Retained panes become reservations;
// if a later unmatched pane retains a path already allocated earlier, rebuild
// with that reservation. At most three panes can become retained.
template<class Find, class Same>
std::array<std::optional<std::wstring>,3> PlanCompareFollowerPaths(
    const std::wstring& original, const std::array<std::wstring,3>& current,
    const std::array<bool,3>& canFollow, Find find, Same same) {
    std::array<bool,3> retain{};
    for (std::size_t i=0;i<retain.size();++i) retain[i]=!canFollow[i];
    for (;;) {
        std::vector<std::wstring> used{original};
        for (std::size_t i=0;i<retain.size();++i)
            if (retain[i] && !current[i].empty()) used.push_back(current[i]);
        std::array<std::optional<std::wstring>,3> result{};
        bool retry=false;
        for (std::size_t i=0;i<retain.size();++i) {
            if (retain[i]) continue;
            auto next=find(i,used);
            if (!next || next->empty() || same(*next,current[i]) ||
                std::any_of(used.begin(),used.end(),[&](const auto& path){return same(path,*next);})) {
                retain[i]=true; retry=true;
                if (!current[i].empty()) used.push_back(current[i]);
                continue;
            }
            used.push_back(*next); result[i]=std::move(next);
        }
        if (!retry) return result;
    }
}

} // namespace fasticc
