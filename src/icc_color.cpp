#include "icc_color.h"
#include "icc_color_core.h"

#include <algorithm>
#include <cstring>
#include <icm.h>

#pragma comment(lib, "mscms.lib")

namespace fasticc {
namespace {

std::uint16_t ReadBigEndian16(const std::uint8_t* bytes) noexcept {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(bytes[0]) << 8u) |
        static_cast<std::uint16_t>(bytes[1]));
}

}  // namespace

std::uint32_t ReadIccBigEndian32(const std::uint8_t* bytes) noexcept {
    return icc_core::ReadBigEndian32(bytes);
}

bool ValidateIccProfileBytes(const std::vector<std::uint8_t>& bytes) noexcept {
    return icc_core::ValidateProfileBytes(bytes);
}

IccProfileColorSpace ClassifyIccProfileColorSpace(const std::vector<std::uint8_t>& bytes) noexcept {
    switch (icc_core::ClassifyProfileColorSpace(bytes)) {
    case icc_core::ProfileColorSpace::Rgb: return IccProfileColorSpace::Rgb;
    case icc_core::ProfileColorSpace::Cmyk: return IccProfileColorSpace::Cmyk;
    case icc_core::ProfileColorSpace::Other: return IccProfileColorSpace::Other;
    case icc_core::ProfileColorSpace::Invalid:
    default: return IccProfileColorSpace::Invalid;
    }
}

bool IsIccProfileRgb(const std::vector<std::uint8_t>& bytes) noexcept {
    return icc_core::IsRgbProfile(bytes);
}

bool IsIccProfileCmyk(const std::vector<std::uint8_t>& bytes) noexcept {
    return icc_core::IsCmykProfile(bytes);
}

bool ExtractPsdDocumentIccProfile(
    const std::vector<std::uint8_t>& psdBytes,
    std::vector<std::uint8_t>& iccProfile) noexcept {
    iccProfile.clear();
    if (psdBytes.size() < 34u || std::memcmp(psdBytes.data(), "8BPS", 4u) != 0) return false;
    const std::uint16_t version = ReadBigEndian16(psdBytes.data() + 4u);
    if (version != 1u && version != 2u) return false;

    std::size_t position = 26u;
    const auto readU32 = [&](std::uint32_t& value) noexcept {
        if (position + 4u > psdBytes.size()) return false;
        value = ReadIccBigEndian32(psdBytes.data() + position);
        position += 4u;
        return true;
    };

    std::uint32_t colorModeLength = 0u;
    if (!readU32(colorModeLength) || colorModeLength > psdBytes.size() - position) return false;
    position += colorModeLength;

    std::uint32_t resourcesLength = 0u;
    if (!readU32(resourcesLength) || resourcesLength > psdBytes.size() - position) return false;
    const std::size_t resourcesEnd = position + resourcesLength;

    while (position + 10u <= resourcesEnd) {
        const bool standardSignature = std::memcmp(psdBytes.data() + position, "8BIM", 4u) == 0;
        const bool alternateSignature = std::memcmp(psdBytes.data() + position, "MeSa", 4u) == 0;
        if (!standardSignature && !alternateSignature) return false;
        position += 4u;

        const std::uint16_t resourceId = ReadBigEndian16(psdBytes.data() + position);
        position += 2u;

        if (position >= resourcesEnd) return false;
        const std::size_t nameLength = psdBytes[position];
        const std::size_t nameFieldLength = 1u + nameLength;
        if (nameFieldLength > resourcesEnd - position) return false;
        position += nameFieldLength;
        if ((nameFieldLength & 1u) != 0u) {
            if (position >= resourcesEnd) return false;
            ++position;
        }

        if (position + 4u > resourcesEnd) return false;
        const std::uint32_t dataLength = ReadIccBigEndian32(psdBytes.data() + position);
        position += 4u;
        if (dataLength > resourcesEnd - position) return false;

        if (resourceId == 1039u) {
            if (dataLength < 128u || dataLength > kMaximumIccProfileBytes) return false;
            try {
                iccProfile.assign(
                    psdBytes.begin() + static_cast<std::ptrdiff_t>(position),
                    psdBytes.begin() + static_cast<std::ptrdiff_t>(position + dataLength));
            } catch (...) {
                iccProfile.clear();
                return false;
            }
            if (!ValidateIccProfileBytes(iccProfile)) {
                iccProfile.clear();
                return false;
            }
            return true;
        }

        position += dataLength;
        if ((dataLength & 1u) != 0u) {
            if (position >= resourcesEnd) return false;
            ++position;
        }
    }
    return false;
}

HRESULT ConvertCmykToSrgbFallback(
    UINT width,
    UINT height,
    const std::vector<std::uint8_t>& conventionalCmyk,
    std::vector<std::uint8_t>& bgraPixels,
    const std::function<bool()>& shouldCancel) {
    return icc_core::ConvertCmykToSrgbFallback(
        width, height, conventionalCmyk, bgraPixels, shouldCancel);
}

void ApplyAlphaPlaneToPbgra(const std::vector<std::uint8_t>& alphaPlane,
    std::vector<std::uint8_t>& bgraPixels) noexcept {
    icc_core::ApplyAlphaPlaneToPbgra(alphaPlane, bgraPixels);
}

HRESULT RenderCmykPaperProof(
    UINT width, UINT height, const std::vector<BYTE>& cmyk,
    const std::vector<BYTE>& alpha, const std::vector<BYTE>& profile,
    const std::wstring& monitorProfilePath, std::vector<BYTE>& pixels,
    const std::function<bool()>& shouldCancel) {
    pixels.clear();
    const auto pixelCount = static_cast<std::uint64_t>(width) * height;
    if (!width || !height || pixelCount > MAXDWORD / 4u ||
        cmyk.size() != pixelCount * 4u || (!alpha.empty() && alpha.size() != pixelCount) ||
        !IsIccProfileCmyk(profile)) return E_INVALIDARG;

    std::vector<BYTE> output(static_cast<std::size_t>(pixelCount) * 4u);
    PROFILE input{PROFILE_MEMBUFFER, const_cast<BYTE*>(profile.data()), static_cast<DWORD>(profile.size())};
    HPROFILE source = OpenColorProfileW(&input, PROFILE_READ, FILE_SHARE_READ, OPEN_EXISTING);
    if (!source) return WINCODEC_ERR_BADIMAGE;
    const auto createTransform = [source](const std::wstring& path) -> HTRANSFORM {
        if (path.empty()) return nullptr;
        PROFILE destination{PROFILE_FILENAME, const_cast<wchar_t*>(path.c_str()),
            static_cast<DWORD>((path.size() + 1u) * sizeof(wchar_t))};
        HPROFILE target = OpenColorProfileW(&destination, PROFILE_READ, FILE_SHARE_READ, OPEN_EXISTING);
        if (!target) return nullptr;
        HPROFILE profiles[]{source, target};
        DWORD intent = INTENT_ABSOLUTE_COLORIMETRIC;
        HTRANSFORM transform = CreateMultiProfileTransform(profiles, 2, &intent, 1, BEST_MODE, 0);
        CloseColorProfile(target);
        return transform;
    };
    HTRANSFORM transform = createTransform(monitorProfilePath);
    if (!transform) {
        wchar_t srgbPath[MAX_PATH]{};
        DWORD bytes = sizeof(srgbPath);
        if (GetStandardColorSpaceProfileW(nullptr, LCS_sRGB, srgbPath, &bytes))
            transform = createTransform(srgbPath);
    }
    CloseColorProfile(source);
    if (!transform) return WINCODEC_ERR_UNSUPPORTEDOPERATION;

    const DWORD stride = width * 4u;
    HRESULT hr = S_OK;
    for (UINT y = 0; y < height;) {
        if (shouldCancel && shouldCancel()) { hr = HRESULT_FROM_WIN32(ERROR_CANCELLED); break; }
        const UINT rows = (std::min)(height - y, 32u);
        const auto offset = static_cast<std::size_t>(y) * stride;
        if (!TranslateBitmapBits(transform, const_cast<BYTE*>(cmyk.data() + offset),
                BM_KYMCQUADS, width, rows, stride, output.data() + offset,
                BM_xRGBQUADS, stride, nullptr, 0)) {
            hr = WINCODEC_ERR_UNSUPPORTEDOPERATION;
            break;
        }
        y += rows;
    }
    DeleteColorTransform(transform);
    if (FAILED(hr)) return hr;
    for (std::size_t i = 3; i < output.size(); i += 4) output[i] = 255;
    if (!alpha.empty()) ApplyAlphaPlaneToPbgra(alpha, output);
    pixels = std::move(output);
    return S_OK;
}

}  // namespace fasticc
