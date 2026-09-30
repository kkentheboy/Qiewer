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

inline bool IsStableProfessionalFormatBadge(std::wstring_view /*pathOrExtension*/) {
    return false;
}

inline std::wstring BakedBadgeLabelForExtension(std::wstring_view pathOrExtension) {
    const std::wstring extension = NormalizeExtension(pathOrExtension);
    if (extension == L".pdf") return L"PDF";
    if (extension == L".exr") return L"EXR";
    if (extension == L".hdr") return L"HDR";
    if (extension == L".pic") return L"PIC";
    if (extension == L".gif") return L"GIF";
    if (extension == L".webp") return L"WEBP";
    if (extension == L".svg") return L"SVG";
    if (extension == L".ico") return L"ICO";
    if (extension == L".bmp" || extension == L".dib" || extension == L".rle") return L"BMP";
    if (extension == L".tif" || extension == L".tiff") return L"TIF";
    if (extension == L".heic" || extension == L".heif") return L"HEIC";
    if (extension == L".avif") return L"AVIF";
    if (extension == L".jxr" || extension == L".wdp" || extension == L".hdp") return L"JXR";
    if (extension == L".fbx") return L"FBX";
    if (extension == L".obj") return L"OBJ";
    if (extension == L".stl") return L"STL";
    if (extension == L".glb") return L"GLB";
    if (extension == L".gltf") return L"GLTF";
    return {};
}

inline std::wstring BakedBadgeLabelForFormatLabel(std::wstring_view formatLabel) {
    const std::wstring normalized = Lowercase(formatLabel);
    if (normalized == L"pdf") return L"PDF";
    if (normalized == L"exr") return L"EXR";
    if (normalized == L"hdr") return L"HDR";
    if (normalized == L"pic") return L"PIC";
    if (normalized == L"gif") return L"GIF";
    if (normalized == L"webp") return L"WEBP";
    if (normalized == L"svg") return L"SVG";
    if (normalized == L"ico") return L"ICO";
    if (normalized == L"bmp" || normalized == L"dib" || normalized == L"rle") return L"BMP";
    if (normalized == L"tif" || normalized == L"tiff") return L"TIF";
    if (normalized == L"heic" || normalized == L"heif") return L"HEIC";
    if (normalized == L"avif") return L"AVIF";
    if (normalized == L"jxr" || normalized == L"wdp" || normalized == L"hdp") return L"JXR";
    if (normalized == L"fbx") return L"FBX";
    if (normalized == L"obj") return L"OBJ";
    if (normalized == L"stl") return L"STL";
    if (normalized == L"glb") return L"GLB";
    if (normalized == L"gltf") return L"GLTF";
    return {};
}

inline bool HasBakedBadgeForExtension(std::wstring_view pathOrExtension) {
    return !BakedBadgeLabelForExtension(pathOrExtension).empty();
}

// Professional formats (PSD/PSB/AI) and EXR preserve Windows native program
// overlays (e.g. Photoshop / Illustrator) and never own the program overlay slot.
inline bool BakedBadgeOwnsProgramOverlay(std::wstring_view /*pathOrExtension*/) {
    return false;
}

// Preserve the default-app-aware TypeOverlay behavior for formats with baked badges.
inline bool UsesDefaultAwareProgramOverlayReplacement(std::wstring_view pathOrExtension) {
    const std::wstring extension = NormalizeExtension(pathOrExtension);
    if (extension.empty()) return false;
    static constexpr std::array<std::wstring_view, 55> kExtensions = {
        L".pdf", L".gif", L".svg", L".webp", L".ico", L".exr", L".hdr", L".pic",
        L".png", L".bmp", L".dib", L".rle", L".tif", L".tiff", L".heic", L".heif",
        L".avif", L".jxr", L".wdp", L".hdp",
        L".fbx", L".obj", L".stl", L".glb", L".gltf",
        L".3fr", L".ari", L".arw", L".bay", L".cr2", L".cr3", L".crw", L".dcr",
        L".dng", L".erf", L".fff", L".gpr", L".iiq", L".k25", L".kdc", L".mef",
        L".mos", L".mrw", L".nef", L".nrw", L".orf", L".pef", L".raf", L".raw",
        L".rw2", L".rwl", L".sr2", L".srf", L".srw", L".x3f",
    };
    return ContainsExtension(kExtensions, extension);
}

// One cache-refresh authority for formats whose older cached thumbnails may
// contain a Qiewer badge. AI is included to flush the retired baked "Ai"
// pixels even though new AI thumbnails deliberately have no baked label.
inline bool ParticipatesInBadgeRefresh(std::wstring_view pathOrExtension) {
    const std::wstring extension = NormalizeExtension(pathOrExtension);
    if (extension.empty()) return false;
    static constexpr std::array<std::wstring_view, 64> kBadgeExtensions = {
        L".psd", L".psb", L".ai",
        L".pdf",
        L".gif", L".apng", L".svg", L".webp", L".ico",
        L".hdr", L".exr", L".pic",
        L".png", L".bmp", L".dib", L".rle", L".tif", L".tiff", L".heic", L".heif",
        L".avif", L".jxl", L".jxr", L".wdp", L".hdp",
        L".fbx", L".obj", L".stl", L".glb", L".gltf", L".blend",
        L".3ds", L".dae", L".ply",
        L".3fr", L".ari", L".arw", L".bay", L".cr2", L".cr3", L".crw", L".dcr",
        L".dng", L".erf", L".fff", L".gpr", L".iiq", L".k25", L".kdc", L".mef",
        L".mos", L".mrw", L".nef", L".nrw", L".orf", L".pef", L".raf", L".raw",
        L".rw2", L".rwl", L".sr2", L".srf", L".srw", L".x3f",
    };
    return ContainsExtension(kBadgeExtensions, extension);
}

}  // namespace fasticc::thumbnail_badge_policy
