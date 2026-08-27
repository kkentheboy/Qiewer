#include "sequence_runtime.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace fasticc {

SequenceBufferPlan BuildSequenceBufferPlan(
    std::size_t frameCount,
    int framesPerSecond,
    double bufferSeconds,
    std::size_t maximumCacheBytes,
    std::size_t estimatedFrameBytes) {
    SequenceBufferPlan plan;
    if (frameCount < 2) {
        return plan;
    }

    const int fps = std::clamp(framesPerSecond, 1, 240);
    const double seconds = std::clamp(bufferSeconds, 0.5, 10.0);
    const std::size_t timeTarget = static_cast<std::size_t>(
        std::ceil(static_cast<double>(fps) * seconds));

    const std::size_t frameBytes = std::max<std::size_t>(1u, estimatedFrameBytes);
    // The current frame also occupies a GPU cache slot. Only the remaining
    // capacity may be promised as forward buffer; never manufacture a two-frame
    // minimum when the configured budget cannot hold it.
    const std::size_t totalCapacity = maximumCacheBytes / frameBytes;
    const std::size_t memoryAhead = totalCapacity > 0u ? totalCapacity - 1u : 0u;
    const std::size_t availableAhead = frameCount - 1u;
    const bool entireSequenceFits = frameCount <= totalCapacity;
    const std::size_t boundedAhead = std::min(memoryAhead, availableAhead);
    plan.desiredFrames = entireSequenceFits
        ? availableAhead
        : std::min<std::size_t>(
            std::min<std::size_t>(timeTarget, 240u),
            boundedAhead);

    // First playback should feel immediate. Decode only a short startup window,
    // then keep filling the larger desired cache in the background. Waiting for
    // the full 2-3 second target made ordinary 50-100 frame sequences appear
    // stuck even when the decoder was healthy.
    const std::size_t startupWindow = static_cast<std::size_t>(
        std::ceil(static_cast<double>(fps) * 0.20));
    plan.initialFrames = plan.desiredFrames == 0u
        ? 0u
        : std::min(plan.desiredFrames,
            std::clamp<std::size_t>(startupWindow, 2u, 12u));

    // After a real decoder stall, a short ~0.15 second cushion is enough to
    // resume without making playback feel stuck. The larger desired cache keeps
    // filling in the background.
    const std::size_t resumeWindow = static_cast<std::size_t>(
        std::ceil(static_cast<double>(fps) * 0.15));
    plan.resumeFrames = plan.desiredFrames == 0u
        ? 0u
        : std::min(
            plan.desiredFrames,
            std::clamp<std::size_t>(resumeWindow, 1u, 10u));

    // Drop back to real-time frame skipping only after the forward buffer has
    // fallen substantially below the resume threshold. A zero-capacity plan
    // remains in drop-frame mode and never pretends to be buffered.
    plan.fallbackFrames = plan.resumeFrames > 2u
        ? std::max<std::size_t>(1u, plan.resumeFrames / 3u)
        : 0u;
    return plan;
}

SequenceBufferUiState ResolveSequenceBufferUiState(
    SequenceBufferUiState previous,
    std::size_t desiredTargetFrames,
    std::size_t contiguousReadyFrames,
    bool allFramesResident,
    bool buffering) {
    // Once a real cache target has been reached, keep the UI completion state
    // stable while playback remains healthy. The adaptive memory ceiling uses
    // live available-memory data and can fluctuate slightly as frames are
    // uploaded; that must not make an already-full buffer bar start moving
    // again. Explicit setting/sequence changes reset `previous` at the caller,
    // while a genuine underrun arrives here as `buffering=true`.
    if (previous.latched && !buffering) {
        return previous;
    }

    SequenceBufferUiState state;
    state.targetFrames = desiredTargetFrames;
    state.latched = false;
    if (!buffering && desiredTargetFrames > 0u &&
        (allFramesResident || contiguousReadyFrames >= desiredTargetFrames)) {
        state.latched = true;
    }
    return state;
}

SequenceFpsRetargetDecision ResolveSequenceFpsRetarget(
    const SequenceBufferPlan& plan,
    std::size_t frameCount,
    std::size_t bufferedAheadFrames,
    bool allFramesResident) {
    SequenceFpsRetargetDecision decision;
    if (frameCount < 2u) {
        decision.ready = true;
        return decision;
    }
    decision.requiredAheadFrames = std::min(plan.desiredFrames, frameCount - 1u);
    decision.ready = decision.requiredAheadFrames == 0u || allFramesResident ||
        bufferedAheadFrames >= decision.requiredAheadFrames;
    return decision;
}

SequenceClockTarget ResolveSequenceClockTarget(
    std::size_t originFrame,
    std::uint64_t elapsedTicks,
    std::uint64_t ticksPerSecond,
    int framesPerSecond,
    std::size_t frameCount,
    bool loop) {
    SequenceClockTarget target;
    if (frameCount == 0 || ticksPerSecond == 0) {
        return target;
    }

    const int fps = std::clamp(framesPerSecond, 1, 240);
    const long double elapsedSeconds = static_cast<long double>(elapsedTicks) /
        static_cast<long double>(ticksPerSecond);
    const long double elapsedFrameValue = std::floor(
        std::max<long double>(0.0L, elapsedSeconds) * static_cast<long double>(fps));
    target.elapsedFrames = elapsedFrameValue >= static_cast<long double>(std::numeric_limits<std::uint64_t>::max())
        ? std::numeric_limits<std::uint64_t>::max()
        : static_cast<std::uint64_t>(elapsedFrameValue);

    const std::uint64_t safeOrigin = static_cast<std::uint64_t>(
        std::min<std::size_t>(originFrame, frameCount - 1u));
    const std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();
    const std::uint64_t absolute = target.elapsedFrames > maximum - safeOrigin
        ? maximum
        : safeOrigin + target.elapsedFrames;

    if (loop) {
        target.frameIndex = static_cast<std::size_t>(absolute % frameCount);
    } else if (absolute >= frameCount) {
        target.frameIndex = frameCount - 1u;
        target.reachedEnd = true;
    } else {
        target.frameIndex = static_cast<std::size_t>(absolute);
    }
    return target;
}

SequencePlaybackTransition ResolveSequencePlaybackMode(
    SequencePlaybackMode current,
    std::size_t contiguousFramesAhead,
    const SequenceBufferPlan& plan,
    bool playbackRequested,
    bool seeking) {
    SequencePlaybackTransition transition;
    if (!playbackRequested) {
        transition.mode = SequencePlaybackMode::Stopped;
    } else if (seeking) {
        transition.mode = SequencePlaybackMode::Seeking;
    } else if (plan.desiredFrames == 0u) {
        transition.mode = SequencePlaybackMode::DropFrameWarmup;
    } else {
        switch (current) {
            case SequencePlaybackMode::BufferedPlayback:
                transition.mode = contiguousFramesAhead <= plan.fallbackFrames
                    ? SequencePlaybackMode::DropFrameWarmup
                    : SequencePlaybackMode::BufferedPlayback;
                break;
            case SequencePlaybackMode::DropFrameWarmup:
            case SequencePlaybackMode::Stopped:
            case SequencePlaybackMode::Seeking:
            default:
                transition.mode = contiguousFramesAhead >= plan.resumeFrames
                    ? SequencePlaybackMode::BufferedPlayback
                    : SequencePlaybackMode::DropFrameWarmup;
                break;
        }
    }
    transition.changed = transition.mode != current;
    return transition;
}

std::size_t FindBestReadyFrame(
    const std::vector<bool>& ready,
    std::size_t target,
    std::size_t maxDistance,
    bool loop) {
    const std::size_t count = ready.size();
    if (count == 0 || target >= count) {
        return count;
    }
    if (ready[target]) {
        return target;
    }

    maxDistance = std::min(maxDistance, count - 1u);
    // Search backward from the real-time target. This presents the freshest
    // decoded frame without showing a future frame before its timestamp.
    for (std::size_t distance = 1; distance <= maxDistance; ++distance) {
        std::size_t candidate = 0;
        if (target >= distance) {
            candidate = target - distance;
        } else if (loop) {
            candidate = (target + count - (distance % count)) % count;
        } else {
            break;
        }
        if (ready[candidate]) {
            return candidate;
        }
    }
    return count;
}

}  // namespace fasticc
