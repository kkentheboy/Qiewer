#include "save_policy.h"

#include <algorithm>
#include <cwctype>

namespace fasticc {

namespace {

std::wstring LowerExtension(std::wstring_view path) {
    const std::size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring_view::npos) return {};
    const std::size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring_view::npos && dot < slash) return {};
    std::wstring ext(path.substr(dot));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return ext;
}

}  // namespace

const SaveCopyFormatInfo* FindSaveCopyFormatInfo(SaveFormat format) noexcept {
    for (const auto& info : kSaveCopyFormats) {
        if (info.format == format) return &info;
    }
    return nullptr;
}

SaveFormat SaveFormatFromExtension(std::wstring_view path) noexcept {
    const std::wstring ext = LowerExtension(path);
    if (ext == L".jpg" || ext == L".jpeg" || ext == L".jpe" || ext == L".jfif") {
        return SaveFormat::Jpeg;
    }
    if (ext == L".png") return SaveFormat::Png;
    if (ext == L".gif") return SaveFormat::Gif;
    if (ext == L".tif" || ext == L".tiff") return SaveFormat::Tiff;
    if (ext == L".bmp" || ext == L".dib" || ext == L".rle") return SaveFormat::Bmp;
    return SaveFormat::PreserveSource;
}

SaveFormat SaveFormatFromPreference(int preference) noexcept {
    for (const auto& info : kSaveCopyFormats) {
        if (info.preferenceValue == preference) return info.format;
    }
    return SaveFormat::PreserveSource;
}

int PreferenceFromSaveFormat(SaveFormat format) noexcept {
    if (const auto* info = FindSaveCopyFormatInfo(format)) {
        return info->preferenceValue;
    }
    return kEditDefaultSaveFormatAuto;
}

bool SaveFormatSupportsCmyk(SaveFormat format) noexcept {
    const auto* info = FindSaveCopyFormatInfo(format);
    return info ? info->supportsCmyk : false;
}

bool SaveFormatSupportsAlpha(SaveFormat format) noexcept {
    const auto* info = FindSaveCopyFormatInfo(format);
    return info ? info->supportsAlpha : false;
}

bool SaveCopySelectionLosesAlpha(
    bool hasMeaningfulAlpha,
    SaveFormat format,
    SaveCopyColorSpace colorSpace) noexcept {
    if (!hasMeaningfulAlpha) return false;
    if (!SaveFormatSupportsAlpha(format)) return true;
    return colorSpace == SaveCopyColorSpace::Cmyk && SaveFormatSupportsCmyk(format);
}

const wchar_t* SaveFormatExtension(SaveFormat format) noexcept {
    if (const auto* info = FindSaveCopyFormatInfo(format)) {
        return info->extension;
    }
    return L".jpg";
}

bool NormalizeSaveCopyBaseName(
    std::wstring_view rawInput,
    SaveFormat targetFormat,
    std::wstring& outBaseName,
    std::wstring* outError,
    bool (*isKnownImage)(std::wstring_view)) {
    outBaseName.clear();
    if (outError) outError->clear();

    std::size_t first = 0u;
    while (first < rawInput.size() && std::iswspace(rawInput[first])) ++first;
    std::size_t last = rawInput.size();
    while (last > first && std::iswspace(rawInput[last - 1u])) --last;
    if (first == last) {
        return true;
    }

    std::wstring candidate(rawInput.substr(first, last - first));
    for (wchar_t ch : candidate) {
        if (ch < 0x20 || ch == L'\\' || ch == L'/' || ch == L':' ||
            ch == L'*' || ch == L'?' || ch == L'"' || ch == L'<' ||
            ch == L'>' || ch == L'|') {
            if (outError) {
                *outError = L"文件名不能包含 \\ / : * ? \" < > | 等非法字符。";
            }
            return false;
        }
    }

    // Win32 ignores trailing dots/spaces. Normalize before every suffix check,
    // including after stripping a suffix, so the final name is authoritative.
    for (;;) {
        while (!candidate.empty() && (candidate.back() == L'.' || std::iswspace(candidate.back())))
            candidate.pop_back();
        if (candidate.empty() || targetFormat == SaveFormat::PreserveSource) break;
        const std::wstring typedExt = LowerExtension(candidate);
        if (typedExt.empty() || (SaveFormatFromExtension(candidate) == SaveFormat::PreserveSource &&
            !(isKnownImage && isKnownImage(candidate)))) break;
        candidate.resize(candidate.size() - typedExt.size());
    }
    if (candidate.empty()) {
        if (outError) *outError = L"文件名无效，请输入有效的名称。";
        return false;
    }
    if (candidate.size() > 180u) {
        if (outError) *outError = L"文件名过长，请控制在 180 个字符以内。";
        return false;
    }

    std::wstring stemPart = candidate;
    const std::size_t dotPos = stemPart.find(L'.');
    if (dotPos != std::wstring::npos) stemPart.resize(dotPos);
    while (!stemPart.empty() && std::iswspace(stemPart.back())) stemPart.pop_back();
    std::wstring upperStem = stemPart;
    std::transform(upperStem.begin(), upperStem.end(), upperStem.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towupper(ch));
    });
    constexpr std::array<const wchar_t*, 22> kReservedNames = {
        L"CON", L"PRN", L"AUX", L"NUL",
        L"COM1", L"COM2", L"COM3", L"COM4", L"COM5", L"COM6", L"COM7", L"COM8", L"COM9",
        L"LPT1", L"LPT2", L"LPT3", L"LPT4", L"LPT5", L"LPT6", L"LPT7", L"LPT8", L"LPT9"
    };
    for (const wchar_t* reserved : kReservedNames) {
        if (upperStem == reserved) {
            if (outError) *outError = L"不能使用 Windows 系统保留文件名。";
            return false;
        }
    }

    outBaseName = std::move(candidate);
    return true;
}

SaveFormat ResolveDefaultCopyFormat(
    SaveFormat sourceFormat,
    bool hasMeaningfulAlpha,
    bool saveOpaqueAsJpeg,
    int defaultCopyFormatPreference,
    bool allowLossyAlphaSelection) noexcept {
    const SaveFormat preferred = SaveFormatFromPreference(defaultCopyFormatPreference);
    if (preferred != SaveFormat::PreserveSource) {
        if (hasMeaningfulAlpha && !allowLossyAlphaSelection && !SaveFormatSupportsAlpha(preferred)) {
            return SaveFormat::Png;
        }
        return preferred;
    }
    if (hasMeaningfulAlpha) {
        if (!saveOpaqueAsJpeg && sourceFormat != SaveFormat::PreserveSource &&
            SaveFormatSupportsAlpha(sourceFormat)) {
            return sourceFormat;
        }
        return SaveFormat::Png;
    }
    if (saveOpaqueAsJpeg) {
        return SaveFormat::Jpeg;
    }
    if (FindSaveCopyFormatInfo(sourceFormat) != nullptr) {
        return sourceFormat;
    }
    return SaveFormat::Png;
}

bool CanUseLosslessSourceTransform(bool imageMatchesSource) {
    return imageMatchesSource;
}

SavePolicyDecision ResolveSavePolicy(const SavePolicyInput& input) {
    SavePolicyDecision decision;

    if (input.sourceKind == SaveSourceKind::StaticRaster &&
        input.overwriteOriginal && input.sourceFormatWritable &&
        (!input.hasMeaningfulAlpha || input.sourceFormatSupportsAlpha)) {
        decision.overwriteSource = true;
        decision.besideSource = true;
        decision.format = SaveFormat::PreserveSource;
        return decision;
    }

    switch (input.sourceKind) {
        case SaveSourceKind::RawPreview:
        case SaveSourceKind::PsdPreview:
            decision.besideSource = input.overwriteOriginal || input.savePreviewBesideSource;
            // RAW/PSD sources are never replaced, but a keyed preview with alpha
            // still has to use an alpha-capable output container.
            decision.format = ResolveDefaultCopyFormat(
                SaveFormat::PreserveSource, input.hasMeaningfulAlpha,
                input.saveOpaqueAsJpeg, input.defaultCopyFormatPreference, false);
            decision.suffix = L"_preview";
            break;
        case SaveSourceKind::AnimatedImage:
        case SaveSourceKind::SequenceFrame:
            decision.besideSource = input.overwriteOriginal || input.savePreviewBesideSource;
            decision.format = ResolveDefaultCopyFormat(
                SaveFormat::PreserveSource, input.hasMeaningfulAlpha,
                input.saveOpaqueAsJpeg, input.defaultCopyFormatPreference, false);
            decision.suffix = L"_frame";
            break;
        case SaveSourceKind::StaticRaster:
        default:
            decision.besideSource = true;
            if (input.hasMeaningfulAlpha && !input.sourceFormatSupportsAlpha &&
                input.overwriteOriginal) {
                // Transparency cannot be represented by formats such as JPEG.
                // Save a same-stem PNG so the caller can optionally replace the
                // source file transactionally after the PNG has been verified.
                decision.format = SaveFormat::Png;
                decision.suffix.clear();
                decision.formatConversion = true;
            } else if (input.hasMeaningfulAlpha && !input.sourceFormatSupportsAlpha &&
                input.defaultCopyFormatPreference == kEditDefaultSaveFormatAuto) {
                decision.format = SaveFormat::Png;
                decision.suffix.clear();
                decision.formatConversion = true;
            } else {
                decision.format = ResolveDefaultCopyFormat(
                    input.sourceFormat, input.hasMeaningfulAlpha,
                    input.saveOpaqueAsJpeg, input.defaultCopyFormatPreference, false);
                decision.suffix = L"_edited";
            }
            break;
    }
    return decision;
}

}  // namespace fasticc
