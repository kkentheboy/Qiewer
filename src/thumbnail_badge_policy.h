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

inline bool ParticipatesInBadgeRefresh(std::wstring_view pathOrExtension) {
    const std::wstring extension = NormalizeExtension(pathOrExtension);
    if (extension.empty()) return false;
    static constexpr std::array<std::wstring_view, 22> kBadgeExtensions = {
        L".psd", L".psb", L".ai", L".pdf",
        L".gif", L".apng", L".webp",
        L".hdr", L".exr", L".pic",
        L".fbx", L".obj", L".stl", L".glb", L".gltf", L".blend",
        L".3ds", L".dae", L".ply",
        L".avif", L".jxl", L".heic",
    };
    return std::find(kBadgeExtensions.begin(), kBadgeExtensions.end(), extension) != kBadgeExtensions.end();
}

}  // namespace fasticc::thumbnail_badge_policy
