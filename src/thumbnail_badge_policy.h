#pragma once

#include <algorithm>
#include <array>
#include <cwctype>
#include <string>
#include <string_view>

namespace fasticc::thumbnail_badge_policy {

inline std::wstring Lowercase(std::wstring_view value) {
    std::wstring normalized(value);
    std::transform(normalized.begin(), normalized.end(), normalized.begin(),
        [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return normalized;
}

inline std::wstring NormalizeExtension(std::wstring_view pathOrExtension) {
    const std::size_t slash = pathOrExtension.find_last_of(L"\\/");
    const std::size_t dot = pathOrExtension.find_last_of(L'.');
    std::wstring extension;
    if (dot != std::wstring_view::npos && (slash == std::wstring_view::npos || dot > slash)) {
        extension.assign(pathOrExtension.substr(dot));
    } else if (!pathOrExtension.empty() && pathOrExtension.front() == L'.') {
        extension.assign(pathOrExtension);
    } else {
        return {};
    }
    std::transform(extension.begin(), extension.end(), extension.begin(),
        [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return extension;
}

template <std::size_t N>
inline bool ContainsExtension(
    const std::array<std::wstring_view, N>& extensions,
    const std::wstring& extension) noexcept {
    return std::find(extensions.begin(), extensions.end(), extension) != extensions.end();
}

inline bool IsStableProfessionalFormatBadge(std::wstring_view pathOrExtension) {
    const std::wstring extension = NormalizeExtension(pathOrExtension);
    return extension == L".psd" || extension == L".psb" || extension == L".ai";
}

inline std::wstring BakedBadgeLabelForExtension(std::wstring_view pathOrExtension) {
    const std::wstring extension = NormalizeExtension(pathOrExtension);
    if (extension == L".psd" || extension == L".psb") return L"Ps";
    if (extension == L".ai") return L"Ai";
    if (extension == L".pdf") return L"PDF";
    return {};
}

inline std::wstring BakedBadgeLabelForFormatLabel(std::wstring_view formatLabel) {
    const std::wstring normalized = Lowercase(formatLabel);
    if (normalized == L"psd" || normalized == L"psb") return L"Ps";
    if (normalized == L"ai") return L"Ai";
    if (normalized == L"pdf") return L"PDF";
    return {};
}

inline bool HasBakedBadgeForExtension(std::wstring_view pathOrExtension) {
    return !BakedBadgeLabelForExtension(pathOrExtension).empty();
}

// PSD/PSB/AI have a stable Qiewer-rendered format badge. Its visibility must
// never depend on the Windows default application or UserChoice ProgID.
inline bool BakedBadgeOwnsProgramOverlay(std::wstring_view pathOrExtension) {
    return IsStableProfessionalFormatBadge(pathOrExtension);
}

// Preserve the pre-existing default-app-aware TypeOverlay behavior for formats
// that already used a Qiewer-rendered badge as a conditional program-overlay
// replacement. This list intentionally does not include PSD/PSB/AI: those are
// governed by BakedBadgeOwnsProgramOverlay above.
inline bool UsesDefaultAwareProgramOverlayReplacement(std::wstring_view pathOrExtension) {
    const std::wstring extension = NormalizeExtension(pathOrExtension);
    if (extension.empty()) return false;
    static constexpr std::array<std::wstring_view, 43> kExtensions = {
        L".pdf", L".gif", L".svg", L".webp", L".ico", L".exr", L".hdr", L".pic",
        L".fbx", L".obj", L".stl", L".glb", L".gltf",
        L".3fr", L".ari", L".arw", L".bay", L".cr2", L".cr3", L".crw", L".dcr",
        L".dng", L".erf", L".fff", L".gpr", L".iiq", L".k25", L".kdc", L".mef",
        L".mos", L".mrw", L".nef", L".nrw", L".orf", L".pef", L".raf", L".raw",
        L".rw2", L".rwl", L".sr2", L".srf", L".srw", L".x3f",
    };
    return ContainsExtension(kExtensions, extension);
}

// One cache-refresh authority for every format whose Qiewer thumbnail pixels
// contain a format badge. The exact Explorer view bucket is still chosen by
// thumbnail_registration.cpp; this policy owns only format participation.
inline bool ParticipatesInBadgeRefresh(std::wstring_view pathOrExtension) {
    const std::wstring extension = NormalizeExtension(pathOrExtension);
    if (extension.empty()) return false;
    static constexpr std::array<std::wstring_view, 54> kBadgeExtensions = {
        L".psd", L".psb", L".ai", L".pdf",
        L".gif", L".apng", L".svg", L".webp", L".ico",
        L".hdr", L".exr", L".pic",
        L".fbx", L".obj", L".stl", L".glb", L".gltf", L".blend",
        L".3ds", L".dae", L".ply",
        L".avif", L".jxl", L".heic",
        L".3fr", L".ari", L".arw", L".bay", L".cr2", L".cr3", L".crw", L".dcr",
        L".dng", L".erf", L".fff", L".gpr", L".iiq", L".k25", L".kdc", L".mef",
        L".mos", L".mrw", L".nef", L".nrw", L".orf", L".pef", L".raf", L".raw",
        L".rw2", L".rwl", L".sr2", L".srf", L".srw", L".x3f",
    };
    return ContainsExtension(kBadgeExtensions, extension);
}

}  // namespace fasticc::thumbnail_badge_policy
