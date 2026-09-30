#pragma once

#include <array>
#include <cmath>

namespace qiewer::raw {

inline bool NormalizeCameraWhiteBalance(std::array<float, 4>& multipliers) noexcept {
    for (std::size_t channel = 0; channel < 3u; ++channel) {
        if (!std::isfinite(multipliers[channel]) || multipliers[channel] <= 0.0f) return false;
    }
    if (!std::isfinite(multipliers[3]) || multipliers[3] <= 0.0f) {
        multipliers[3] = multipliers[1];
    }
    return std::isfinite(multipliers[3]) && multipliers[3] > 0.0f;
}

inline std::array<float, 4> ResolveRawWhiteBalance(
    std::array<float, 4> camera,
    std::array<float, 4> fallback) noexcept {
    if (NormalizeCameraWhiteBalance(camera)) return camera;
    if (NormalizeCameraWhiteBalance(fallback)) return fallback;
    return {{1.0f, 1.0f, 1.0f, 1.0f}};
}

}  // namespace qiewer::raw
