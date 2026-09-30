#include "../../src/sequence_runtime.h"

#include <cstdio>

int main() {
    fasticc::SequenceRuntimeState state;
    if (state.playbackMode != fasticc::SequencePlaybackMode::Stopped) return 1;
    if (state.bufferUi.targetFrames != 0u || state.bufferUi.latched) return 2;
    state.playbackMode = fasticc::SequencePlaybackMode::BufferedPlayback;
    state.bufferUi = {8u, true};
    state.ResetBufferUi();
    if (state.bufferUi.targetFrames != 0u || state.bufferUi.latched) return 3;
    state.ResetPlayback();
    if (state.playbackMode != fasticc::SequencePlaybackMode::Stopped) return 4;
    const auto transition = fasticc::ResolveSequencePlaybackMode(
        state.playbackMode, 5u, fasticc::SequenceBufferPlan{8u, 2u, 4u, 1u}, true, false);
    if (transition.mode != fasticc::SequencePlaybackMode::BufferedPlayback) return 5;
    std::puts("PASS: sequence runtime state");
    return 0;
}
