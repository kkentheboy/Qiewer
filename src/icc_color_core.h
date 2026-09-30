#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace fasticc::icc_core {

constexpr std::size_t kMaximumProfileBytes = 16u * 1024u * 1024u;

enum class ProfileColorSpace : std::uint8_t {
    Invalid,
    Rgb,
    Cmyk,
    Other,
};

inline std::uint32_t ReadBigEndian32(const std::uint8_t* bytes) noexcept {
    if (!bytes) return 0u;
    return (static_cast<std::uint32_t>(bytes[0]) << 24u) |
        (static_cast<std::uint32_t>(bytes[1]) << 16u) |
        (static_cast<std::uint32_t>(bytes[2]) << 8u) |
        static_cast<std::uint32_t>(bytes[3]);
}

inline bool ValidateProfileBytes(const std::vector<std::uint8_t>& bytes) noexcept {
    if (bytes.size() < 128u || bytes.size() > kMaximumProfileBytes) return false;
    const std::uint32_t declaredSize = ReadBigEndian32(bytes.data());
    if (declaredSize < 128u || declaredSize > bytes.size()) return false;
    if (bytes[36] != 'a' || bytes[37] != 'c' || bytes[38] != 's' || bytes[39] != 'p') return false;
    const bool pcsXyz = bytes[20] == 'X' && bytes[21] == 'Y' && bytes[22] == 'Z' && bytes[23] == ' ';
    const bool pcsLab = bytes[20] == 'L' && bytes[21] == 'a' && bytes[22] == 'b' && bytes[23] == ' ';
    if (!pcsXyz && !pcsLab) return false;
    if (declaredSize >= 132u) {
        const std::uint32_t tagCount = ReadBigEndian32(bytes.data() + 128u);
        if (tagCount > 4096u) return false;
        const std::uint64_t tableEnd = 132ull + static_cast<std::uint64_t>(tagCount) * 12ull;
        if (tableEnd > declaredSize || tableEnd > bytes.size()) return false;
    }
    return true;
}

inline ProfileColorSpace ClassifyProfileColorSpace(
    const std::vector<std::uint8_t>& bytes) noexcept {
    if (!ValidateProfileBytes(bytes)) return ProfileColorSpace::Invalid;
    if (bytes[16] == 'R' && bytes[17] == 'G' && bytes[18] == 'B' && bytes[19] == ' ') {
        return ProfileColorSpace::Rgb;
    }
    if (bytes[16] == 'C' && bytes[17] == 'M' && bytes[18] == 'Y' && bytes[19] == 'K') {
        return ProfileColorSpace::Cmyk;
    }
    return ProfileColorSpace::Other;
}

inline bool IsRgbProfile(const std::vector<std::uint8_t>& bytes) noexcept {
    return ClassifyProfileColorSpace(bytes) == ProfileColorSpace::Rgb;
}

inline bool IsCmykProfile(const std::vector<std::uint8_t>& bytes) noexcept {
    return ClassifyProfileColorSpace(bytes) == ProfileColorSpace::Cmyk;
}

inline HRESULT ConvertCmykToSrgbFallback(
    UINT width,
    UINT height,
    const std::vector<std::uint8_t>& conventionalCmyk,
    std::vector<std::uint8_t>& bgraPixels,
    const std::function<bool()>& shouldCancel = {}) {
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

inline void ApplyAlphaPlaneToPbgra(
    const std::vector<std::uint8_t>& alphaPlane,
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

}  // namespace fasticc::icc_core
