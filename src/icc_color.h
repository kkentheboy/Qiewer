#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace fasticc {

constexpr std::size_t kMaximumIccProfileBytes = 16u * 1024u * 1024u;

enum class IccProfileColorSpace : std::uint8_t {
    Invalid,
    Rgb,
    Cmyk,
    Other
};

std::uint32_t ReadIccBigEndian32(const std::uint8_t* bytes) noexcept;
bool ValidateIccProfileBytes(const std::vector<std::uint8_t>& bytes) noexcept;
IccProfileColorSpace ClassifyIccProfileColorSpace(const std::vector<std::uint8_t>& bytes) noexcept;
bool IsIccProfileRgb(const std::vector<std::uint8_t>& bytes) noexcept;
bool IsIccProfileCmyk(const std::vector<std::uint8_t>& bytes) noexcept;

bool ExtractPsdDocumentIccProfile(
    const std::vector<std::uint8_t>& psdBytes,
    std::vector<std::uint8_t>& iccProfile) noexcept;

// Converts conventional non-premultiplied CMYK bytes to Qiewer's BGRA sRGB
// fallback representation only when no valid CMYK ICC transform is available.
HRESULT ConvertCmykToSrgbFallback(
    UINT width,
    UINT height,
    const std::vector<std::uint8_t>& conventionalCmyk,
    std::vector<std::uint8_t>& bgraPixels,
    const std::function<bool()>& shouldCancel = {});

void ApplyAlphaPlaneToPbgra(const std::vector<std::uint8_t>& alphaPlane,
    std::vector<std::uint8_t>& bgraPixels) noexcept;

}  // namespace fasticc
