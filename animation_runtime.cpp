#include "animation_runtime.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace fasticc {


AnimationProxyPlan BuildAnimationProxyPlan(
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    std::uint32_t frameCount,
    std::uint64_t maximumBytes,
    std::uint32_t maximumEdge,
    double minimumScale) {
    AnimationProxyPlan plan;
    if (sourceWidth == 0 || sourceHeight == 0 || frameCount <= 1 || maximumBytes == 0) {
        return plan;
    }
    const long double sourceBytes = static_cast<long double>(sourceWidth) *
        static_cast<long double>(sourceHeight) * 4.0L * static_cast<long double>(frameCount);
    if (!std::isfinite(static_cast<double>(sourceBytes)) || sourceBytes <= 0.0L) return plan;

    long double scale = 1.0L;
    if (sourceBytes > static_cast<long double>(maximumBytes)) {
        scale = std::sqrt(static_cast<long double>(maximumBytes) / sourceBytes) * 0.97L;
    }
    if (maximumEdge > 0u) {
        const std::uint32_t sourceEdge = std::max(sourceWidth, sourceHeight);
        if (sourceEdge > maximumEdge) {
            scale = std::min(scale, static_cast<long double>(maximumEdge) / sourceEdge);
        }
    }
    minimumScale = std::clamp(minimumScale, 0.01, 1.0);
    if (scale + 1e-12L < static_cast<long double>(minimumScale)) return plan;
    scale = std::clamp(scale, 0.01L, 1.0L);

    std::uint32_t width = std::max<std::uint32_t>(
        1u, static_cast<std::uint32_t>(std::floor(sourceWidth * scale)));
    std::uint32_t height = std::max<std::uint32_t>(
        1u, static_cast<std::uint32_t>(std::floor(sourceHeight * scale)));
    auto calculateBytes = [frameCount](std::uint32_t w, std::uint32_t h) -> std::uint64_t {
        const long double bytes = static_cast<long double>(w) * h * 4.0L * frameCount;
        if (bytes > static_cast<long double>(std::numeric_limits<std::uint64_t>::max())) {
            return std::numeric_limits<std::uint64_t>::max();
        }
        return static_cast<std::uint64_t>(bytes);
    };
    std::uint64_t estimated = calculateBytes(width, height);
    while (estimated > maximumBytes && (width > 1u || height > 1u)) {
        if (width >= height && width > 1u) --width;
        else if (height > 1u) --height;
        estimated = calculateBytes(width, height);
    }
    const double actualScale = std::min(
        static_cast<double>(width) / sourceWidth,
        static_cast<double>(height) / sourceHeight);
    if (actualScale + 1e-12 < minimumScale || estimated > maximumBytes) return plan;

    plan.width = width;
    plan.height = height;
    plan.scale = actualScale;
    plan.estimatedBytes = estimated;
    plan.playable = true;
    return plan;
}

std::uint32_t NormalizeAnimationDelayMs(std::uint32_t delayMs) {
    // Browsers and mature image viewers clamp zero/very small delays to avoid
    // a busy loop while still respecting intentionally fast animation.
    if (delayMs == 0) return 100u;
    return std::clamp(delayMs, 20u, 60000u);
}

AnimationTimeline BuildAnimationTimeline(const std::vector<std::uint32_t>& delaysMs) {
    AnimationTimeline timeline;
    timeline.frameEndMs.reserve(delaysMs.size());
    std::uint64_t accumulated = 0;
    for (const std::uint32_t delay : delaysMs) {
        const std::uint64_t normalized = NormalizeAnimationDelayMs(delay);
        if (accumulated > std::numeric_limits<std::uint64_t>::max() - normalized) {
            timeline.frameEndMs.clear();
            timeline.cycleMs = 0;
            return timeline;
        }
        accumulated += normalized;
        timeline.frameEndMs.push_back(accumulated);
    }
    timeline.cycleMs = accumulated;
    return timeline;
}

AnimationClockTarget ResolveAnimationClockTarget(
    std::uint64_t elapsedMs,
    const AnimationTimeline& timeline,
    bool loop) {
    AnimationClockTarget target;
    if (timeline.frameEndMs.empty() || timeline.cycleMs == 0) return target;

    std::uint64_t position = elapsedMs;
    if (loop) {
        position %= timeline.cycleMs;
    } else if (position >= timeline.cycleMs) {
        target.frameIndex = timeline.frameEndMs.size() - 1u;
        target.reachedEnd = true;
        return target;
    }

    const auto found = std::upper_bound(
        timeline.frameEndMs.begin(), timeline.frameEndMs.end(), position);
    target.frameIndex = static_cast<std::size_t>(
        std::distance(timeline.frameEndMs.begin(), found));
    if (target.frameIndex >= timeline.frameEndMs.size()) {
        target.frameIndex = timeline.frameEndMs.size() - 1u;
    }
    return target;
}

}  // namespace fasticc
