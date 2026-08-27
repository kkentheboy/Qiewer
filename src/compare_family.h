#pragma once

#include <string>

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

} // namespace fasticc
