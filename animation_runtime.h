#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace fasticc {

struct AnimationTimeline {
    std::vector<std::uint64_t> frameEndMs;
    std::uint64_t cycleMs = 0;
};


struct AnimationProxyPlan {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    double scale = 0.0;
    std::uint64_t estimatedBytes = 0;
    bool playable = false;
};

AnimationProxyPlan BuildAnimationProxyPlan(
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    std::uint32_t frameCount,
    std::uint64_t maximumBytes,
    std::uint32_t maximumEdge = 0u,
    double minimumScale = 0.10);

std::uint32_t NormalizeAnimationDelayMs(std::uint32_t delayMs);
AnimationTimeline BuildAnimationTimeline(const std::vector<std::uint32_t>& delaysMs);

struct AnimationClockTarget {
    std::size_t frameIndex = 0;
    bool reachedEnd = false;
};

AnimationClockTarget ResolveAnimationClockTarget(
    std::uint64_t elapsedMs,
    const AnimationTimeline& timeline,
    bool loop);

}  // namespace fasticc
