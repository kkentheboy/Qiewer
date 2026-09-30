#pragma once

#include "animation_runtime.h"
#include "image_types.h"
#include "sequence_runtime.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace fasticc {

struct SequencePlaybackReconcileResult {
    bool bufferingChanged = false;
    bool modeChanged = false;
};

// Owns numbered-sequence / embedded-animation business state. Platform timer
// handles, QPC scheduling and Win32 control text synchronization remain with
// the presentation coordinator.
class SequenceSessionRuntime {
public:
    bool Available() const noexcept { return available_; }
    bool UsesEmbeddedAnimation() const noexcept { return usesEmbeddedAnimation_; }
    const std::shared_ptr<DecodedImage>& AnimatedSource() const noexcept { return animatedSource_; }
    const AnimationTimeline& AnimationTimelineState() const noexcept { return animationTimeline_; }
    std::uint64_t AnimationClockOffsetMs() const noexcept { return animationClockOffsetMs_; }

    bool Playing() const noexcept { return playing_; }
    bool PlaybackRequested() const noexcept { return playbackRequested_; }
    bool Buffering() const noexcept { return buffering_; }
    bool FpsRetargetPending() const noexcept { return fpsRetargetPending_; }
    bool ResumeAfterFpsRetarget() const noexcept { return resumeAfterFpsRetarget_; }
    bool StartedOnce() const noexcept { return startedOnce_; }
    bool Scrubbing() const noexcept { return scrubbing_; }
    SequencePlaybackMode PlaybackMode() const noexcept { return runtimeState_.playbackMode; }
    const SequenceBufferUiState& BufferUiState() const noexcept { return runtimeState_.bufferUi; }

    void ResetBufferUi() noexcept { runtimeState_.bufferUi = {}; }

    SequenceBufferUiState UpdateBufferUi(
        std::size_t desiredTargetFrames,
        std::size_t contiguousReadyFrames,
        bool allFramesResident) noexcept {
        runtimeState_.bufferUi = ResolveSequenceBufferUiState(
            runtimeState_.bufferUi,
            desiredTargetFrames,
            contiguousReadyFrames,
            allFramesResident,
            runtimeState_.playbackMode == SequencePlaybackMode::DropFrameWarmup);
        if (runtimeState_.bufferUi.latched &&
            runtimeState_.playbackMode == SequencePlaybackMode::Stopped) {
            buffering_ = false;
        }
        return runtimeState_.bufferUi;
    }

    void RequestPlaybackWarmup() noexcept {
        playbackRequested_ = true;
        playing_ = false;
        buffering_ = true;
        runtimeState_.playbackMode = SequencePlaybackMode::DropFrameWarmup;
        runtimeState_.bufferUi.latched = false;
    }

    void StartBufferedPlayback(bool markAllFramesResident = false) noexcept {
        playbackRequested_ = true;
        playing_ = true;
        buffering_ = false;
        startedOnce_ = true;
        if (markAllFramesResident) allFramesResident_ = true;
        runtimeState_.playbackMode = SequencePlaybackMode::BufferedPlayback;
    }

    void MarkPlaybackHealthy() noexcept {
        buffering_ = false;
        runtimeState_.playbackMode = SequencePlaybackMode::BufferedPlayback;
    }

    void StopPlayback() noexcept {
        playbackRequested_ = false;
        playing_ = false;
        buffering_ = false;
        runtimeState_.playbackMode = SequencePlaybackMode::Stopped;
    }

    void MarkTimerUnavailable() noexcept {
        // Preserve the user's playback request so a later scheduler recovery can
        // still resume; only the claim that playback is currently running changes.
        playing_ = false;
    }

    void ResetPlaybackSession() noexcept {
        StopPlayback();
        startedOnce_ = false;
        fpsRetargetPending_ = false;
        resumeAfterFpsRetarget_ = false;
        ResetBufferUi();
    }

    void BeginFpsRetarget() noexcept {
        resumeAfterFpsRetarget_ = playbackRequested_ || playing_;
        fpsRetargetPending_ = true;
    }

    bool ApplyFpsRetargetDecision(bool ready) noexcept {
        const bool shouldResume = resumeAfterFpsRetarget_;
        if (ready) {
            fpsRetargetPending_ = false;
            playbackRequested_ = shouldResume;
            playing_ = shouldResume;
            buffering_ = false;
            runtimeState_.playbackMode = shouldResume
                ? SequencePlaybackMode::BufferedPlayback
                : SequencePlaybackMode::Stopped;
            if (shouldResume) startedOnce_ = true;
        } else {
            fpsRetargetPending_ = true;
            playbackRequested_ = shouldResume;
            playing_ = false;
            buffering_ = true;
            runtimeState_.playbackMode = SequencePlaybackMode::DropFrameWarmup;
            runtimeState_.bufferUi.latched = false;
        }
        return shouldResume;
    }

    void BeginScrub(int x) noexcept {
        scrubbing_ = true;
        lastScrubX_ = x;
        runtimeState_.playbackMode = SequencePlaybackMode::Seeking;
    }
    void UpdateScrubX(int x) noexcept { lastScrubX_ = x; }
    void EndScrub() noexcept { scrubbing_ = false; }

    SequencePlaybackReconcileResult ReconcilePlayback(
        bool embeddedAnimation,
        bool active,
        bool terminalWithoutAheadFrames,
        std::size_t contiguousFramesAhead,
        const SequenceBufferPlan& plan) noexcept {
        const bool previousBuffering = buffering_;
        const SequencePlaybackMode previousMode = runtimeState_.playbackMode;

        if (embeddedAnimation) {
            buffering_ = false;
            allFramesResident_ = active;
            runtimeState_.playbackMode = (playbackRequested_ && playing_)
                ? SequencePlaybackMode::BufferedPlayback
                : SequencePlaybackMode::Stopped;
        } else if (terminalWithoutAheadFrames) {
            buffering_ = false;
            runtimeState_.playbackMode = scrubbing_
                ? SequencePlaybackMode::Seeking
                : ((playbackRequested_ && playing_)
                    ? SequencePlaybackMode::BufferedPlayback
                    : SequencePlaybackMode::Stopped);
        } else {
            const SequencePlaybackTransition transition = ResolveSequencePlaybackMode(
                runtimeState_.playbackMode,
                contiguousFramesAhead,
                plan,
                playbackRequested_ && playing_,
                scrubbing_);
            runtimeState_.playbackMode = transition.mode;
            buffering_ = runtimeState_.playbackMode == SequencePlaybackMode::DropFrameWarmup;
            if (buffering_) runtimeState_.bufferUi.latched = false;
        }

        return SequencePlaybackReconcileResult{
            previousBuffering != buffering_,
            previousMode != runtimeState_.playbackMode};
    }

    bool AllFramesResident() const noexcept { return allFramesResident_; }
    std::size_t GpuReadyCount() const noexcept { return gpuReadyCount_; }
    std::size_t GpuBudgetBytes() const noexcept { return gpuBudgetBytes_; }
    int LastScrubX() const noexcept { return lastScrubX_; }
    bool FrameLoadPending() const noexcept { return frameLoadPending_; }
    const std::vector<std::wstring>& Frames() const noexcept { return frames_; }
    const std::vector<std::uint64_t>& FrameNumbers() const noexcept { return frameNumbers_; }
    const std::wstring& Prefix() const noexcept { return prefix_; }
    const std::wstring& Suffix() const noexcept { return suffix_; }
    std::size_t MinimumDigits() const noexcept { return minimumDigits_; }
    std::size_t MaximumDigits() const noexcept { return maximumDigits_; }
    std::size_t Cursor() const noexcept { return cursor_; }
    int Fps() const noexcept { return fps_; }
    bool UpdatingFpsControl() const noexcept { return updatingFpsControl_; }
    bool FpsShowsSourceTiming() const noexcept { return fpsShowsSourceTiming_; }
    bool UpdatingFrameControl() const noexcept { return updatingFrameControl_; }
    const std::vector<std::uint8_t>& CandidateFlags() const noexcept { return candidateFlags_; }
    const std::vector<std::size_t>& SecondMarkerIndices() const noexcept { return secondMarkerIndices_; }

    // Source/session ownership -------------------------------------------------
    void SetAvailability(bool available) noexcept { available_ = available; }

    void ResetEmbeddedAnimationState() noexcept {
        usesEmbeddedAnimation_ = false;
        animatedSource_.reset();
        animationTimeline_ = {};
        animationClockOffsetMs_ = 0u;
    }

    void ClearFrameCatalog(bool clearGpuBudget = true) {
        frameLoadPending_ = false;
        frames_.clear();
        frameNumbers_.clear();
        prefix_.clear();
        suffix_.clear();
        minimumDigits_ = 0u;
        maximumDigits_ = 0u;
        cursor_ = 0u;
        gpuReadyCount_ = 0u;
        allFramesResident_ = false;
        if (clearGpuBudget) gpuBudgetBytes_ = 0u;
    }

    void ClearSequenceContent(bool clearGpuBudget = true) {
        available_ = false;
        ClearFrameCatalog(clearGpuBudget);
    }

    void ResetForNewSource(std::size_t candidateCount = 0u) {
        ClearSequenceContent();
        ResetEmbeddedAnimationState();
        candidateFlags_.assign(candidateCount, 0u);
        ResetSecondMarkerCache(nullptr, 0u, false);
    }

    bool ConfigureEmbeddedAnimation(
        std::shared_ptr<DecodedImage> source,
        AnimationTimeline timeline,
        std::wstring sourceKey,
        std::size_t cursor) {
        if (!source || !source->IsAnimated()) return false;
        const std::size_t frameCount = source->animationSrgbFrames.size();
        if (frameCount <= 1u || timeline.cycleMs == 0u || timeline.frameEndMs.size() != frameCount) return false;
        animatedSource_ = std::move(source);
        usesEmbeddedAnimation_ = true;
        animationTimeline_ = std::move(timeline);
        frames_.assign(frameCount, std::move(sourceKey));
        frameNumbers_.resize(frameCount);
        for (std::size_t index = 0; index < frameCount; ++index) {
            frameNumbers_[index] = static_cast<std::uint64_t>(index + 1u);
        }
        prefix_.clear();
        suffix_.clear();
        minimumDigits_ = 0u;
        maximumDigits_ = 0u;
        cursor_ = std::min(cursor, frameCount - 1u);
        animationClockOffsetMs_ = EmbeddedFrameStartMs(cursor_);
        available_ = true;
        gpuBudgetBytes_ = 0u;
        gpuReadyCount_ = frameCount;
        allFramesResident_ = true;
        frameLoadPending_ = false;
        return true;
    }

    void CommitNumberedSequence(
        std::vector<std::wstring> frames,
        std::vector<std::uint64_t> frameNumbers,
        std::size_t cursor,
        std::wstring prefix,
        std::wstring suffix,
        std::size_t minimumDigits,
        std::size_t maximumDigits,
        std::size_t requestedGpuBudgetBytes) {
        ResetEmbeddedAnimationState();
        frames_ = std::move(frames);
        frameNumbers_ = std::move(frameNumbers);
        available_ = frames_.size() > 1u;
        cursor_ = frames_.empty() ? 0u : std::min(cursor, frames_.size() - 1u);
        prefix_ = std::move(prefix);
        suffix_ = std::move(suffix);
        minimumDigits_ = minimumDigits;
        maximumDigits_ = maximumDigits;
        if (gpuBudgetBytes_ == 0u) gpuBudgetBytes_ = requestedGpuBudgetBytes;
        frameLoadPending_ = false;
    }

    void SetCandidateFlags(std::vector<std::uint8_t> flags, std::size_t expectedCount) {
        candidateFlags_ = std::move(flags);
        if (candidateFlags_.size() != expectedCount) candidateFlags_.assign(expectedCount, 0u);
    }
    void ResetCandidateFlags(std::size_t count) { candidateFlags_.assign(count, 0u); }
    void ClearCandidateFlags() noexcept { candidateFlags_.clear(); }
    bool CandidateAvailable(std::size_t index) const noexcept {
        return index < candidateFlags_.size() && candidateFlags_[index] != 0u;
    }

    // Frame/GPU residency ownership -------------------------------------------
    void SetGpuBudgetBytes(std::size_t bytes) noexcept { gpuBudgetBytes_ = bytes; }
    void EnsureGpuBudgetBytes(std::size_t bytes) noexcept {
        if (gpuBudgetBytes_ == 0u) gpuBudgetBytes_ = bytes;
    }
    void ResetGpuResidency() noexcept {
        gpuReadyCount_ = 0u;
        allFramesResident_ = false;
    }
    void SetGpuResidency(std::size_t readyCount, bool allResident) noexcept {
        gpuReadyCount_ = readyCount;
        allFramesResident_ = allResident;
    }
    void IncrementGpuReadyCount() noexcept { ++gpuReadyCount_; }
    void RemoveGpuReadyFrames(std::size_t removedCount) noexcept {
        gpuReadyCount_ = removedCount >= gpuReadyCount_ ? 0u : gpuReadyCount_ - removedCount;
        allFramesResident_ = false;
    }
    void MarkResidencyIncomplete() noexcept { allFramesResident_ = false; }
    void SetAllFramesResident(bool resident) noexcept { allFramesResident_ = resident; }

    void CompleteFrameLoad() noexcept { frameLoadPending_ = false; }
    void CommitDisplayedFrame(std::size_t index) noexcept {
        cursor_ = index;
        frameLoadPending_ = false;
    }
    void BeginDirectFrameLoad(std::size_t index) noexcept {
        cursor_ = index;
        frameLoadPending_ = true;
    }
    void SetCursor(std::size_t index) noexcept { cursor_ = index; }
    void SetAnimationClockOffsetMs(std::uint64_t offset) noexcept { animationClockOffsetMs_ = offset; }

    // User/UI value synchronization -------------------------------------------
    void SetFps(int fps) noexcept { fps_ = fps; }
    void BeginFpsControlUpdate() noexcept { updatingFpsControl_ = true; }
    void EndFpsControlUpdate() noexcept { updatingFpsControl_ = false; }
    void SetFpsShowsSourceTiming(bool sourceTiming) noexcept { fpsShowsSourceTiming_ = sourceTiming; }
    void BeginFrameControlUpdate() noexcept { updatingFrameControl_ = true; }
    void EndFrameControlUpdate() noexcept { updatingFrameControl_ = false; }

    // One-second marker cache --------------------------------------------------
    bool SecondMarkerCacheMatches(
        const DecodedImage* source,
        std::size_t frameCount,
        bool embedded) const noexcept {
        return secondMarkerSource_ == source &&
            secondMarkerFrameCount_ == frameCount &&
            secondMarkerFps_ == fps_ &&
            secondMarkerEmbedded_ == embedded;
    }
    void ResetSecondMarkerCache(
        const DecodedImage* source,
        std::size_t frameCount,
        bool embedded) {
        secondMarkerSource_ = source;
        secondMarkerFrameCount_ = frameCount;
        secondMarkerFps_ = fps_;
        secondMarkerEmbedded_ = embedded;
        secondMarkerIndices_.clear();
    }
    void AddSecondMarkerIndex(std::size_t index) { secondMarkerIndices_.push_back(index); }

private:
    std::uint64_t EmbeddedFrameStartMs(std::size_t index) const noexcept {
        if (index == 0u || animationTimeline_.frameEndMs.empty()) return 0u;
        const std::size_t previous = std::min(index - 1u, animationTimeline_.frameEndMs.size() - 1u);
        return animationTimeline_.frameEndMs[previous];
    }

    bool available_ = false;
    bool usesEmbeddedAnimation_ = false;
    std::shared_ptr<DecodedImage> animatedSource_;
    AnimationTimeline animationTimeline_{};
    SequenceRuntimeState runtimeState_{};
    std::uint64_t animationClockOffsetMs_ = 0u;
    bool playing_ = false;
    bool playbackRequested_ = false;
    bool buffering_ = false;
    bool fpsRetargetPending_ = false;
    bool resumeAfterFpsRetarget_ = false;
    bool startedOnce_ = false;
    bool allFramesResident_ = false;
    std::size_t gpuReadyCount_ = 0u;
    std::size_t gpuBudgetBytes_ = 0u;
    bool scrubbing_ = false;
    int lastScrubX_ = 0;
    bool frameLoadPending_ = false;
    std::vector<std::wstring> frames_;
    std::vector<std::uint64_t> frameNumbers_;
    std::wstring prefix_;
    std::wstring suffix_;
    std::size_t minimumDigits_ = 0u;
    std::size_t maximumDigits_ = 0u;
    std::size_t cursor_ = 0u;
    int fps_ = 24;
    bool updatingFpsControl_ = false;
    bool fpsShowsSourceTiming_ = false;
    bool updatingFrameControl_ = false;
    std::vector<std::uint8_t> candidateFlags_;
    std::vector<std::size_t> secondMarkerIndices_;
    const DecodedImage* secondMarkerSource_ = nullptr;
    std::size_t secondMarkerFrameCount_ = 0u;
    int secondMarkerFps_ = 0;
    bool secondMarkerEmbedded_ = false;
};

} // namespace fasticc
