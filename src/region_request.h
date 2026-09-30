#pragma once

#include "image_surface.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace fasticc {

struct SourceId {
    std::wstring value;
    bool Empty() const noexcept { return value.empty(); }
};

enum class RegionQuality : std::uint8_t {
    Preview,
    HighQuality
};

enum class PriorityClass : std::uint8_t {
    VisibleViewport = 0u,
    ForegroundFull = 1u,
    ImmediateNeighbor = 2u,
    ShortRetention = 3u,
    Thumbnail = 4u,
    Background = 5u
};

struct RegionRequest {
    SourceId sourceId;
    SurfaceRect rect{};
    std::uint32_t resolutionLevel = 0u;
    std::uint32_t halo = 0u;
    RegionQuality quality = RegionQuality::HighQuality;
    GenerationTag generation{};
};

struct ImageSourceCapabilities {
    bool metadata = false;
    bool preview = false;
    bool full = false;
    bool region = false;
    bool nativePyramid = false;
};

enum class LargeRasterStage : std::uint8_t {
    Preview,
    VisibleRegion,
    FullHighQuality,
    ImmediateNeighbor
};

struct LargeRasterPlan {
    std::array<LargeRasterStage, 4u> stages{};
    std::size_t count = 0u;

    bool Contains(LargeRasterStage stage) const noexcept {
        for (std::size_t i = 0u; i < count; ++i) {
            if (stages[i] == stage) return true;
        }
        return false;
    }
};

inline LargeRasterPlan BuildLargeRasterPlan(const ImageSourceCapabilities& capabilities) noexcept {
    LargeRasterPlan plan{};
    const auto append = [&](LargeRasterStage stage) {
        if (plan.count < plan.stages.size()) plan.stages[plan.count++] = stage;
    };
    if (capabilities.preview) append(LargeRasterStage::Preview);
    if (capabilities.region) append(LargeRasterStage::VisibleRegion);
    if (capabilities.full) append(LargeRasterStage::FullHighQuality);
    if (capabilities.full || capabilities.region) append(LargeRasterStage::ImmediateNeighbor);
    return plan;
}

inline constexpr ImageSourceCapabilities LegacyFullFrameCapabilities(bool previewAvailable = true) noexcept {
    // Legacy WIC/TinyEXR/RAW/PSD adapters may return bounded previews, but that
    // is not equivalent to true source-region decode. Keep region=false until
    // the backend can prove that it reads only the requested source region.
    return {true, previewAvailable, true, false, false};
}

}  // namespace fasticc
