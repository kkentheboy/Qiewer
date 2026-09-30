#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace fasticc {

struct SequenceBufferPlan {
    std::size_t desiredFrames = 0;
    std::size_t initialFrames = 0;
    std::size_t resumeFrames = 0;
    std::size_t fallbackFrames = 0;
};

SequenceBufferPlan BuildSequenceBufferPlan(
    std::size_t frameCount,
    int framesPerSecond,
    double bufferSeconds,
    std::size_t maximumCacheBytes,
    std::size_t estimatedFrameBytes);

struct SequenceBufferUiState {
    std::size_t targetFrames = 0;
    bool latched = false;
};

SequenceBufferUiState ResolveSequenceBufferUiState(
    SequenceBufferUiState previous,
    std::size_t desiredTargetFrames,
    std::size_t contiguousReadyFrames,
    bool allFramesResident,
    bool buffering);

struct SequenceFpsRetargetDecision {
    std::size_t requiredAheadFrames = 0;
    bool ready = false;
};

SequenceFpsRetargetDecision ResolveSequenceFpsRetarget(
    const SequenceBufferPlan& plan,
    std::size_t frameCount,
    std::size_t bufferedAheadFrames,
    bool allFramesResident);

struct SequenceClockTarget {
    std::size_t frameIndex = 0;
    std::uint64_t elapsedFrames = 0;
    bool reachedEnd = false;
};

SequenceClockTarget ResolveSequenceClockTarget(
    std::size_t originFrame,
    std::uint64_t elapsedTicks,
    std::uint64_t ticksPerSecond,
    int framesPerSecond,
    std::size_t frameCount,
    bool loop);

enum class SequencePlaybackMode {
    Stopped,
    DropFrameWarmup,
    BufferedPlayback,
    Seeking
};

struct SequenceRuntimeState {
    SequencePlaybackMode playbackMode = SequencePlaybackMode::Stopped;
    SequenceBufferUiState bufferUi{};

    void ResetBufferUi() noexcept { bufferUi = {}; }
    void ResetPlayback() noexcept { playbackMode = SequencePlaybackMode::Stopped; }
};

struct SequencePlaybackTransition {
    SequencePlaybackMode mode = SequencePlaybackMode::Stopped;
    bool changed = false;
};

SequencePlaybackTransition ResolveSequencePlaybackMode(
    SequencePlaybackMode current,
    std::size_t contiguousFramesAhead,
    const SequenceBufferPlan& plan,
    bool playbackRequested,
    bool seeking);

// Finds the most recent ready frame at or before target while walking in the
// playback direction. It never searches more than maxDistance frames and
// returns frameCount when no suitable frame exists.
std::size_t FindBestReadyFrame(
    const std::vector<bool>& ready,
    std::size_t target,
    std::size_t maxDistance,
    bool loop);

}  // namespace fasticc
