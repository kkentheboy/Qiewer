#include "icc_color.h"
#include "icc_color_core.h"

#include <cstring>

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

}  // namespace fasticc
