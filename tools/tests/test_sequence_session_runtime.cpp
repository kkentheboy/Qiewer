#include "sequence_session_runtime.h"

#include <cassert>

int main() {
    fasticc::SequenceSessionRuntime s;
    assert(!s.Available());
    assert(!s.Playing());
    assert(!s.PlaybackRequested());
    assert(!s.Buffering());
    assert(s.PlaybackMode() == fasticc::SequencePlaybackMode::Stopped);

    s.CommitNumberedSequence(
        {L"0001.png", L"0002.png"}, {1u, 2u}, 0u, L"", L".png", 4u, 4u, 64u * 1024u * 1024u);
    s.SetFps(30);
    assert(s.Available());
    assert(s.Frames().size() == 2u);
    assert(s.FrameNumbers().size() == 2u);
    assert(s.Cursor() == 0u);
    assert(s.Fps() == 30);
    assert(s.GpuBudgetBytes() == 64u * 1024u * 1024u);

    s.RequestPlaybackWarmup();
    assert(s.PlaybackRequested());
    assert(!s.Playing());
    assert(s.Buffering());
    assert(s.PlaybackMode() == fasticc::SequencePlaybackMode::DropFrameWarmup);

    s.StartBufferedPlayback();
    assert(s.PlaybackRequested());
    assert(s.Playing());
    assert(!s.Buffering());
    assert(s.StartedOnce());
    assert(s.PlaybackMode() == fasticc::SequencePlaybackMode::BufferedPlayback);

    s.BeginFpsRetarget();
    assert(s.FpsRetargetPending());
    assert(s.ResumeAfterFpsRetarget());
    assert(s.ApplyFpsRetargetDecision(false));
    assert(s.PlaybackRequested());
    assert(!s.Playing());
    assert(s.Buffering());
    assert(s.PlaybackMode() == fasticc::SequencePlaybackMode::DropFrameWarmup);
    assert(s.ApplyFpsRetargetDecision(true));
    assert(s.Playing());
    assert(!s.Buffering());

    s.BeginScrub(42);
    assert(s.Scrubbing());
    assert(s.LastScrubX() == 42);
    assert(s.PlaybackMode() == fasticc::SequencePlaybackMode::Seeking);
    s.UpdateScrubX(51);
    assert(s.LastScrubX() == 51);
    s.EndScrub();
    assert(!s.Scrubbing());

    s.ResetBufferUi();
    const auto ui = s.UpdateBufferUi(4u, 4u, true);
    assert(ui.targetFrames == 4u);
    assert(ui.latched);

    s.StopPlayback();
    assert(!s.PlaybackRequested());
    assert(!s.Playing());
    assert(!s.Buffering());
    assert(s.PlaybackMode() == fasticc::SequencePlaybackMode::Stopped);

    s.ResetPlaybackSession();
    assert(!s.StartedOnce());
    assert(!s.FpsRetargetPending());
    assert(!s.ResumeAfterFpsRetarget());
    assert(s.BufferUiState().targetFrames == 0u);
    assert(!s.BufferUiState().latched);

    s.BeginDirectFrameLoad(1u);
    assert(s.Cursor() == 1u && s.FrameLoadPending());
    s.CommitDisplayedFrame(1u);
    assert(!s.FrameLoadPending());
    s.SetGpuResidency(2u, true);
    s.RemoveGpuReadyFrames(1u);
    assert(s.GpuReadyCount() == 1u && !s.AllFramesResident());
    s.ResetCandidateFlags(3u);
    assert(!s.CandidateAvailable(1u));
    s.SetCandidateFlags({0u, 1u, 0u}, 3u);
    assert(s.CandidateAvailable(1u));
    s.ResetSecondMarkerCache(nullptr, 2u, false);
    s.AddSecondMarkerIndex(0u);
    assert(s.SecondMarkerCacheMatches(nullptr, 2u, false));
    assert(s.SecondMarkerIndices().size() == 1u);
    s.ClearFrameCatalog();
    assert(s.Frames().empty() && s.FrameNumbers().empty());
    assert(s.GpuReadyCount() == 0u && !s.AllFramesResident());

    {
        fasticc::SequenceRuntimeState state;
        assert(state.playbackMode == fasticc::SequencePlaybackMode::Stopped);
        assert(state.bufferUi.targetFrames == 0u && !state.bufferUi.latched);
        state.playbackMode = fasticc::SequencePlaybackMode::BufferedPlayback;
        state.bufferUi = {8u, true};
        state.ResetBufferUi();
        assert(state.bufferUi.targetFrames == 0u && !state.bufferUi.latched);
        state.ResetPlayback();
        assert(state.playbackMode == fasticc::SequencePlaybackMode::Stopped);
        const auto transition = fasticc::ResolveSequencePlaybackMode(
            state.playbackMode, 5u, fasticc::SequenceBufferPlan{8u, 2u, 4u, 1u}, true, false);
        assert(transition.mode == fasticc::SequencePlaybackMode::BufferedPlayback);
    }
    return 0;
}
