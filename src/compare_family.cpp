#include "compare_family.h"

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <string_view>

namespace fasticc {
namespace {

std::wstring Lower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return value;
}

bool IsDigits(std::wstring_view text) noexcept {
    if (text.empty()) return false;
    for (wchar_t ch : text) {
        if (ch < L'0' || ch > L'9') return false;
    }
    return true;
}

int ParseOrdinal(std::wstring_view text) noexcept {
    if (!IsDigits(text) || text.size() > 6u) return -1;
    int value = 0;
    for (wchar_t ch : text) value = value * 10 + static_cast<int>(ch - L'0');
    return value;
}

bool IsVersionNumberToken(std::wstring_view token) noexcept {
    if (token.size() < 2u) return false;
    if (token.front() == L'v' && IsDigits(token.substr(1u))) return true;
    if (token.size() > 3u && token.substr(0u, 3u) == L"ver" && IsDigits(token.substr(3u))) return true;
    if (token.size() > 7u && token.substr(0u, 7u) == L"version" && IsDigits(token.substr(7u))) return true;
    return false;
}

std::wstring CanonicalVariant(std::wstring_view raw) {
    std::wstring token = Lower(std::wstring(raw));
    if (token == L"orig" || token == L"source" || token == L"base") return L"original";
    if (token == L"edit" || token == L"edited") return L"edited";
    if (token == L"grey" || token == L"gray" || token == L"greyscale" || token == L"grayscale") return L"grayscale";
    if (token == L"copy" || token == L"duplicate") return L"copy";
    return token;
}

bool IsKnownVariantToken(std::wstring_view raw) {
    const std::wstring token = Lower(std::wstring(raw));
    if ((IsDigits(token) && token.size() <= 3u) || IsVersionNumberToken(token)) return true;
    static constexpr std::wstring_view known[] = {
        L"original", L"orig", L"source", L"base", L"final", L"edit", L"edited",
        L"copy", L"duplicate", L"grey", L"gray", L"greyscale", L"grayscale",
        L"greyedge", L"rgbuv", L"polyrect", L"crossrepair", L"repair", L"fixed",
        L"restore", L"restored", L"compressed", L"compress", L"preview", L"result"
    };
    for (std::wstring_view item : known) {
        if (token == item) return true;
    }
    return false;
}

std::wstring PreviousMeaningfulField(std::wstring_view stem, std::size_t before) {
    std::size_t end = before;
    while (end > 0u && (stem[end - 1u] == L'_' || stem[end - 1u] == L'-')) --end;
    while (end > 0u) {
        const std::size_t separator = stem.find_last_of(L"_-", end - 1u);
        const std::size_t start = separator == std::wstring_view::npos ? 0u : separator + 1u;
        if (start < end) {
            const std::wstring_view token = stem.substr(start, end - start);
            if (!IsDigits(token)) return std::wstring(token);
        }
        if (separator == std::wstring_view::npos || separator == 0u) break;
        end = separator;
        while (end > 0u && (stem[end - 1u] == L'_' || stem[end - 1u] == L'-')) --end;
    }
    return {};
}

std::wstring VariantDisplayLabel(std::wstring_view originalStem,
                                 std::size_t variantStart,
                                 std::wstring_view rawVariant) {
    if (!IsDigits(rawVariant)) return std::wstring(rawVariant);
    if (const std::wstring previous = PreviousMeaningfulField(originalStem, variantStart);
        !previous.empty() && IsVersionNumberToken(Lower(previous))) {
        // render_v72_01: the numeric suffix is an export/index slot and v72 is
        // the useful version label. For ordinary photo_1/photo_2 names, however,
        // showing the base stem for every item makes the version display
        // indistinguishable, so keep the actual numeric suffix.
        return previous;
    }
    return std::wstring(rawVariant);
}

CompareFamilyDescriptor ParseStrongIndexed(const std::wstring& originalStem,
                                           const std::wstring& lowerStem) {
    CompareFamilyDescriptor out;
    const std::size_t marker = lowerStem.rfind(L"__");
    if (marker == std::wstring::npos || marker == 0u || marker + 2u >= lowerStem.size()) return out;
    const std::wstring_view tail(lowerStem.data() + marker + 2u, lowerStem.size() - marker - 2u);
    std::size_t ordinalEnd = 0u;
    while (ordinalEnd < tail.size() && tail[ordinalEnd] >= L'0' && tail[ordinalEnd] <= L'9') {
        ++ordinalEnd;
    }
    int ordinal = -1;
    std::size_t variantOffset = 0u;
    if (ordinalEnd > 0u) {
        ordinal = ParseOrdinal(tail.substr(0u, ordinalEnd));
        if (ordinal < 0) return out;
        variantOffset = ordinalEnd;
        while (variantOffset < tail.size() &&
               (tail[variantOffset] == L'_' || tail[variantOffset] == L'-')) {
            ++variantOffset;
        }
        if (variantOffset >= tail.size()) return out;
    } else {
        // A doubled separator is itself an explicit version boundary. Accept
        // known semantic forms such as "__restore" without leaving the second
        // underscore in the family key.
        if (!IsKnownVariantToken(tail)) return out;
    }
    out.familyKey = lowerStem.substr(0u, marker);
    const std::size_t variantStart = marker + 2u + variantOffset;
    const std::wstring_view originalVariant(
        originalStem.data() + variantStart, originalStem.size() - variantStart);
    out.variantKey = CanonicalVariant(tail.substr(variantOffset));
    out.variantLabel = VariantDisplayLabel(originalStem, variantStart, originalVariant);
    out.ordinal = ordinal;
    out.explicitVariant = true;
    return out;
}

CompareFamilyDescriptor ParseGenericTrailingVariant(const std::wstring& originalStem,
                                                    const std::wstring& lowerStem) {
    CompareFamilyDescriptor out;
    const std::size_t separator = lowerStem.find_last_of(L"_-");
    if (separator == std::wstring::npos || separator == 0u || separator + 1u >= lowerStem.size()) return out;
    const std::wstring_view tail(lowerStem.data() + separator + 1u, lowerStem.size() - separator - 1u);
    if (!IsKnownVariantToken(tail)) return out;

    out.familyKey = lowerStem.substr(0u, separator);
    const std::size_t variantStart = separator + 1u;
    const std::wstring_view originalTail(
        originalStem.data() + variantStart, originalStem.size() - variantStart);
    out.variantKey = CanonicalVariant(tail);
    out.variantLabel = VariantDisplayLabel(originalStem, variantStart, originalTail);
    out.ordinal = IsDigits(tail) ? ParseOrdinal(tail) : -1;
    out.explicitVariant = true;
    return out;
}

bool IsOriginalLike(const CompareFamilyDescriptor& descriptor) noexcept {
    return descriptor.variantKey.empty() || descriptor.variantKey == L"original";
}

} // namespace

CompareFamilyDescriptor DescribeCompareFamilyPath(const std::wstring& path) {
    if (path.empty()) return {};
    const std::wstring stem = std::filesystem::path(path).stem().wstring();
    if (stem.empty()) return {};
    const std::wstring lowerStem = Lower(stem);

    if (auto strong = ParseStrongIndexed(stem, lowerStem); strong.valid()) return strong;
    if (auto generic = ParseGenericTrailingVariant(stem, lowerStem); generic.valid()) return generic;

    CompareFamilyDescriptor base;
    base.familyKey = lowerStem;
    base.variantKey = L"original";
    base.variantLabel.clear();
    base.explicitVariant = false;
    return base;
}

bool SameCompareFamily(const CompareFamilyDescriptor& a,
                       const CompareFamilyDescriptor& b) noexcept {
    return a.valid() && b.valid() && a.familyKey == b.familyKey;
}

int CompareFamilyVariantMatchScore(const CompareFamilyDescriptor& desired,
                                   const CompareFamilyDescriptor& candidate) noexcept {
    if (!candidate.valid()) return -1;
    int score = 0;
    if (!desired.variantKey.empty() && desired.variantKey == candidate.variantKey) score += 1000;
    if (desired.ordinal >= 0 && desired.ordinal == candidate.ordinal) score += 300;
    if (IsOriginalLike(desired) && IsOriginalLike(candidate)) score += 180;
    if (candidate.variantKey == L"original") score += 20;
    if (!candidate.explicitVariant) score += 5;
    return score;
}

} // namespace fasticc
