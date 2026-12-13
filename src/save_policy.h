#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace fasticc {

enum class SaveSourceKind {
    StaticRaster,
    PsdPreview,
    RawPreview,
    AnimatedImage,
    SequenceFrame
};

enum class SaveFormat {
    PreserveSource,
    Jpeg,
    Png,
    Gif,
    Tiff,
    Bmp
};

enum class SaveCopyColorSpace : std::uint8_t {
    Auto = 0,
    Rgb = 1,
    Cmyk = 2
};

struct SaveCopyFormatInfo {
    SaveFormat format;
    int preferenceValue;
    const wchar_t* label;
    const wchar_t* shortLabel;
    const wchar_t* extension;
    bool supportsCmyk;
    bool supportsAlpha;
    bool supportsQuality;
};

inline constexpr std::array<SaveCopyFormatInfo, 5> kSaveCopyFormats = {{
    {SaveFormat::Jpeg, 1, L"JPEG (*.jpg)",  L"JPEG", L".jpg",  true,  false, true},
    {SaveFormat::Png,  2, L"PNG (*.png)",   L"PNG",  L".png",  false, true,  false},
    {SaveFormat::Gif,  3, L"GIF (*.gif)",   L"GIF",  L".gif",  false, true,  false},
    {SaveFormat::Tiff, 4, L"TIFF (*.tiff)", L"TIFF", L".tiff", true,  true,  false},
    {SaveFormat::Bmp,  5, L"BMP (*.bmp)",   L"BMP",  L".bmp",  false, false, false},
}};

inline constexpr int kEditDefaultSaveFormatAuto = 0;
inline constexpr int kEditDefaultSaveFormatMax = 5;

struct SaveCopyOptions {
    bool explicitChoice = false;
    SaveFormat format = SaveFormat::Jpeg;
    SaveCopyColorSpace colorSpace = SaveCopyColorSpace::Auto;
    int jpegQuality = 95;
    std::wstring customBaseName;
    std::wstring explicitOutputPath; // absolute, user-confirmed, never overwrite
};

struct SavePolicyInput {
    SaveSourceKind sourceKind = SaveSourceKind::StaticRaster;
    bool overwriteOriginal = false;
    bool sourceFormatWritable = false;
    bool sourceFormatSupportsAlpha = false;
    bool hasMeaningfulAlpha = false;
    bool savePreviewBesideSource = true;
    bool saveOpaqueAsJpeg = true;
    SaveFormat sourceFormat = SaveFormat::PreserveSource;
    int defaultCopyFormatPreference = kEditDefaultSaveFormatAuto;
};

struct SavePolicyDecision {
    bool overwriteSource = false;
    bool besideSource = false;
    SaveFormat format = SaveFormat::Jpeg;
    std::wstring suffix;
    bool formatConversion = false;
};

const SaveCopyFormatInfo* FindSaveCopyFormatInfo(SaveFormat format) noexcept;
SaveFormat SaveFormatFromExtension(std::wstring_view path) noexcept;
SaveFormat SaveFormatFromPreference(int preference) noexcept;
int PreferenceFromSaveFormat(SaveFormat format) noexcept;
bool SaveFormatSupportsCmyk(SaveFormat format) noexcept;
bool SaveFormatSupportsAlpha(SaveFormat format) noexcept;
bool SaveCopySelectionLosesAlpha(
    bool hasMeaningfulAlpha,
    SaveFormat format,
    SaveCopyColorSpace colorSpace) noexcept;
const wchar_t* SaveFormatExtension(SaveFormat format) noexcept;
bool NormalizeSaveCopyBaseName(
    std::wstring_view rawInput,
    SaveFormat targetFormat,
    std::wstring& outBaseName,
    std::wstring* outError = nullptr,
    bool (*isKnownImage)(std::wstring_view) = nullptr);
SaveFormat ResolveDefaultCopyFormat(
    SaveFormat sourceFormat,
    bool hasMeaningfulAlpha,
    bool saveOpaqueAsJpeg,
    int defaultCopyFormatPreference,
    bool allowLossyAlphaSelection = false) noexcept;

SavePolicyDecision ResolveSavePolicy(const SavePolicyInput& input);
bool CanUseLosslessSourceTransform(bool imageMatchesSource);

}  // namespace fasticc
