#include "icc_color.h"

#include <cstring>
#include <limits>

namespace fasticc {
namespace {

std::uint16_t ReadBigEndian16(const std::uint8_t* bytes) noexcept {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(bytes[0]) << 8u) |
        static_cast<std::uint16_t>(bytes[1]));
}

}  // namespace

std::uint32_t ReadIccBigEndian32(const std::uint8_t* bytes) noexcept {
    if (!bytes) return 0u;
    return (static_cast<std::uint32_t>(bytes[0]) << 24u) |
        (static_cast<std::uint32_t>(bytes[1]) << 16u) |
        (static_cast<std::uint32_t>(bytes[2]) << 8u) |
        static_cast<std::uint32_t>(bytes[3]);
}

bool ValidateIccProfileBytes(const std::vector<std::uint8_t>& bytes) noexcept {
    if (bytes.size() < 128u || bytes.size() > kMaximumIccProfileBytes) return false;
    const std::uint32_t declaredSize = ReadIccBigEndian32(bytes.data());
    if (declaredSize < 128u || declaredSize > bytes.size()) return false;
    if (bytes[36] != 'a' || bytes[37] != 'c' || bytes[38] != 's' || bytes[39] != 'p') return false;
    const bool pcsXyz = bytes[20] == 'X' && bytes[21] == 'Y' && bytes[22] == 'Z' && bytes[23] == ' ';
    const bool pcsLab = bytes[20] == 'L' && bytes[21] == 'a' && bytes[22] == 'b' && bytes[23] == ' ';
    if (!pcsXyz && !pcsLab) return false;
    if (declaredSize >= 132u) {
        const std::uint32_t tagCount = ReadIccBigEndian32(bytes.data() + 128u);
        if (tagCount > 4096u) return false;
        const std::uint64_t tableEnd = 132ull + static_cast<std::uint64_t>(tagCount) * 12ull;
        if (tableEnd > declaredSize || tableEnd > bytes.size()) return false;
    }
    return true;
}

IccProfileColorSpace ClassifyIccProfileColorSpace(const std::vector<std::uint8_t>& bytes) noexcept {
    if (!ValidateIccProfileBytes(bytes)) return IccProfileColorSpace::Invalid;
    if (bytes[16] == 'R' && bytes[17] == 'G' && bytes[18] == 'B' && bytes[19] == ' ') {
        return IccProfileColorSpace::Rgb;
    }
    if (bytes[16] == 'C' && bytes[17] == 'M' && bytes[18] == 'Y' && bytes[19] == 'K') {
        return IccProfileColorSpace::Cmyk;
    }
    return IccProfileColorSpace::Other;
}

bool IsIccProfileRgb(const std::vector<std::uint8_t>& bytes) noexcept {
    return ClassifyIccProfileColorSpace(bytes) == IccProfileColorSpace::Rgb;
}

bool IsIccProfileCmyk(const std::vector<std::uint8_t>& bytes) noexcept {
    return ClassifyIccProfileColorSpace(bytes) == IccProfileColorSpace::Cmyk;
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

        // Photoshop Image Resource 1039 (0x040F) is the document ICC profile.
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
    bgraPixels.clear();
    if (width == 0u || height == 0u) return E_INVALIDARG;
    const std::uint64_t pixelCount64 = static_cast<std::uint64_t>(width) * height;
    if (pixelCount64 > SIZE_MAX / 4u ||
        conventionalCmyk.size() < static_cast<std::size_t>(pixelCount64) * 4u) return E_INVALIDARG;
    try {
        bgraPixels.resize(static_cast<std::size_t>(pixelCount64) * 4u);
    } catch (...) {
        return E_OUTOFMEMORY;
    }
    const std::size_t pixelCount = static_cast<std::size_t>(pixelCount64);
    for (std::size_t index = 0u; index < pixelCount; ++index) {
        if ((index & 0x7fffu) == 0u && shouldCancel && shouldCancel()) {
            bgraPixels.clear();
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        }
        const std::uint8_t* source = conventionalCmyk.data() + index * 4u;
        std::uint8_t* target = bgraPixels.data() + index * 4u;
        const UINT inverseK = 255u - source[3];
        const UINT red = ((255u - source[0]) * inverseK + 127u) / 255u;
        const UINT green = ((255u - source[1]) * inverseK + 127u) / 255u;
        const UINT blue = ((255u - source[2]) * inverseK + 127u) / 255u;
        target[0] = static_cast<std::uint8_t>(blue);
        target[1] = static_cast<std::uint8_t>(green);
        target[2] = static_cast<std::uint8_t>(red);
        target[3] = 255u;
    }
    return S_OK;
}

void ApplyAlphaPlaneToPbgra(const std::vector<std::uint8_t>& alphaPlane,
    std::vector<std::uint8_t>& bgraPixels) noexcept {
    if (alphaPlane.empty() || bgraPixels.size() / 4u < alphaPlane.size()) return;
    for (std::size_t index = 0u; index < alphaPlane.size(); ++index) {
        std::uint8_t* pixel = bgraPixels.data() + index * 4u;
        const UINT alpha = alphaPlane[index];
        pixel[0] = static_cast<std::uint8_t>((static_cast<UINT>(pixel[0]) * alpha + 127u) / 255u);
        pixel[1] = static_cast<std::uint8_t>((static_cast<UINT>(pixel[1]) * alpha + 127u) / 255u);
        pixel[2] = static_cast<std::uint8_t>((static_cast<UINT>(pixel[2]) * alpha + 127u) / 255u);
        pixel[3] = static_cast<std::uint8_t>(alpha);
    }
}

}  // namespace fasticc
