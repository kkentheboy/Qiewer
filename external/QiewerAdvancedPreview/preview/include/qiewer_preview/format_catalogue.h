#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace qiewer::preview {

// This is the extension-only format authority shared by the lightweight
// PreviewCore probe and the host's ordinary image policy. It intentionally
// contains no filesystem, codec, Shell, or GPU work.
enum class FormatRoute : std::uint8_t {
    Unknown,
    HostRaster,
    DeferredPreview2D,
    Model3D,
};

enum class FormatFeature : std::uint32_t {
    None = 0u,
    ImageExtension = 1u << 0u,
    Raw = 1u << 1u,
    Psd = 1u << 2u,
    Ai = 1u << 3u,
    PbrCandidate = 1u << 4u,
    FastPathPredecode = 1u << 5u,
    SequenceCandidate = 1u << 6u,
    JpegFamily = 1u << 7u,
    Editable = 1u << 8u,
    AlphaCapableEditable = 1u << 9u,
};

constexpr FormatFeature operator|(FormatFeature left, FormatFeature right) noexcept {
    return static_cast<FormatFeature>(static_cast<std::uint32_t>(left) |
                                      static_cast<std::uint32_t>(right));
}

constexpr FormatFeature operator&(FormatFeature left, FormatFeature right) noexcept {
    return static_cast<FormatFeature>(static_cast<std::uint32_t>(left) &
                                      static_cast<std::uint32_t>(right));
}

constexpr bool HasFormatFeature(FormatFeature value, FormatFeature feature) noexcept {
    return (static_cast<std::uint32_t>(value) & static_cast<std::uint32_t>(feature)) != 0u;
}

struct FormatDescriptor final {
    const wchar_t* extension = L"";
    FormatRoute route = FormatRoute::Unknown;
    FormatFeature features = FormatFeature::None;
};

namespace detail {

constexpr FormatFeature kCommonHostRaster =
    FormatFeature::ImageExtension | FormatFeature::SequenceCandidate;

constexpr FormatFeature kFastHostRaster =
    kCommonHostRaster | FormatFeature::FastPathPredecode;

constexpr FormatFeature kPbrHostRaster =
    kFastHostRaster | FormatFeature::PbrCandidate;

// Keep all extension classification in this one table. SVG remains a
// host-raster/Shell path whose source dimensions and viewport upgrades stay
// outside this extension catalogue; DDS/TGA and HDR/PIC/EXR remain
// PreviewCore-owned deferred formats, and PDF is absent because its document
// route has a separate authority.
inline constexpr std::array<FormatDescriptor, 63> kFormats = {{
    {L".bmp",  FormatRoute::HostRaster, kPbrHostRaster | FormatFeature::Editable},
    {L".dib",  FormatRoute::HostRaster, kFastHostRaster | FormatFeature::Editable},
    {L".rle",  FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Editable},
    {L".jpg",  FormatRoute::HostRaster, kPbrHostRaster | FormatFeature::JpegFamily | FormatFeature::Editable},
    {L".jpeg", FormatRoute::HostRaster, kPbrHostRaster | FormatFeature::JpegFamily | FormatFeature::Editable},
    {L".jpe",  FormatRoute::HostRaster, kFastHostRaster | FormatFeature::JpegFamily | FormatFeature::Editable},
    {L".jfif", FormatRoute::HostRaster, kFastHostRaster | FormatFeature::JpegFamily | FormatFeature::Editable},
    {L".png",  FormatRoute::HostRaster, kPbrHostRaster | FormatFeature::Editable | FormatFeature::AlphaCapableEditable},
    {L".gif",  FormatRoute::HostRaster, kFastHostRaster},
    {L".tif",  FormatRoute::HostRaster, kPbrHostRaster | FormatFeature::Editable | FormatFeature::AlphaCapableEditable},
    {L".tiff", FormatRoute::HostRaster, kPbrHostRaster | FormatFeature::Editable | FormatFeature::AlphaCapableEditable},
    {L".webp", FormatRoute::HostRaster, kPbrHostRaster},
    {L".heic", FormatRoute::HostRaster, kCommonHostRaster},
    {L".heif", FormatRoute::HostRaster, kCommonHostRaster},
    {L".avif", FormatRoute::HostRaster, kCommonHostRaster},
    {L".jxr",  FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Editable | FormatFeature::AlphaCapableEditable},
    {L".wdp",  FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Editable | FormatFeature::AlphaCapableEditable},
    {L".hdp",  FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Editable | FormatFeature::AlphaCapableEditable},
    {L".ico",  FormatRoute::HostRaster, kCommonHostRaster},
    {L".svg",  FormatRoute::HostRaster, FormatFeature::ImageExtension},
    {L".psd",  FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Psd},
    {L".psb",  FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Psd},
    {L".ai",   FormatRoute::HostRaster, FormatFeature::ImageExtension | FormatFeature::Ai},

    {L".3fr", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".ari", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".arw", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".bay", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".cr2", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".cr3", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".crw", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".dcr", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".dng", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".erf", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".fff", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".gpr", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".iiq", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".k25", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".kdc", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".mef", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".mos", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".mrw", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".nef", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".nrw", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".orf", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".pef", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".raf", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".raw", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".rw2", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".rwl", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".sr2", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".srf", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".srw", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},
    {L".x3f", FormatRoute::HostRaster, kCommonHostRaster | FormatFeature::Raw},

    {L".exr", FormatRoute::DeferredPreview2D, FormatFeature::None},
    {L".hdr", FormatRoute::DeferredPreview2D, FormatFeature::None},
    {L".pic", FormatRoute::DeferredPreview2D, FormatFeature::None},
    {L".tga", FormatRoute::DeferredPreview2D,
        FormatFeature::ImageExtension | FormatFeature::PbrCandidate},
    {L".dds", FormatRoute::DeferredPreview2D,
        FormatFeature::ImageExtension | FormatFeature::PbrCandidate},

    {L".fbx",  FormatRoute::Model3D, FormatFeature::None},
    {L".obj",  FormatRoute::Model3D, FormatFeature::None},
    {L".stl",  FormatRoute::Model3D, FormatFeature::None},
    {L".glb",  FormatRoute::Model3D, FormatFeature::None},
    {L".gltf", FormatRoute::Model3D, FormatFeature::None},
}};

inline std::wstring_view ExtensionView(std::wstring_view pathOrExtension) noexcept {
    const std::size_t slash = pathOrExtension.find_last_of(L"\\/");
    const std::size_t dot = pathOrExtension.find_last_of(L'.');
    if (dot == std::wstring_view::npos ||
        (slash != std::wstring_view::npos && dot <= slash)) {
        return {};
    }
    return pathOrExtension.substr(dot);
}

inline bool EqualsExtension(std::wstring_view left, const wchar_t* right) noexcept {
    if (!right || left.empty()) return false;
    std::size_t index = 0u;
    for (; right[index] != L'\0'; ++index) {
        if (index >= left.size()) return false;
        wchar_t actual = left[index];
        wchar_t expected = right[index];
        if (actual >= L'A' && actual <= L'Z') actual = static_cast<wchar_t>(actual + (L'a' - L'A'));
        if (expected >= L'A' && expected <= L'Z') expected = static_cast<wchar_t>(expected + (L'a' - L'A'));
        if (actual != expected) return false;
    }
    return index == left.size();
}

}  // namespace detail

// `pathOrExtension` may be a complete path or a bare extension. Matching is
// case-insensitive for Windows paths and returns a stable descriptor owned by
// the catalogue. Unknown extensions return a descriptor with Unknown route.
inline const FormatDescriptor& DescribeFormat(std::wstring_view pathOrExtension) noexcept {
    static constexpr FormatDescriptor kUnknown{};
    const std::wstring_view extension = detail::ExtensionView(pathOrExtension);
    if (extension.empty()) return kUnknown;
    for (const auto& format : detail::kFormats) {
        if (detail::EqualsExtension(extension, format.extension)) return format;
    }
    return kUnknown;
}

} // namespace qiewer::preview
