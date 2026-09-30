#include "browse_runtime.h"

#include <algorithm>

namespace fasticc {

BrowseNavigationState AdvanceBrowseNavigation(
    BrowseNavigationState state,
    int direction,
    std::uint64_t nowMs,
    std::uint64_t burstWindowMs,
    bool persistentVisualBurst) noexcept {
    if (direction == 0) {
        state.fast = false;
        state.visualBurst = false;
        state.burstCount = 0;
        return state;
    }
    const int normalizedDirection = direction < 0 ? -1 : 1;
    const bool insideWindow = state.lastTickMs != 0u && nowMs >= state.lastTickMs &&
        nowMs - state.lastTickMs <= burstWindowMs;
    if (insideWindow) {
        state.burstCount = std::min(state.burstCount + 1, 32);
    } else {
        state.burstCount = 1;
    }
    state.lastTickMs = nowMs;
    state.lastDirection = normalizedDirection;
    // Every accepted image navigation enters the bounded fast-preview lane.
    // burstCount is still useful for direction/prefetch heuristics, but making
    // the first hop wait for the normal foreground decoder creates a visible
    // hole when a user starts a rapid tap sequence: the first request is
    // cancelled by the second before any frame can be presented.  The settle
    // timer promotes the final 720px proxy after navigation stops.
    state.fast = state.burstCount >= 1;
    // Cadence and persistent visuals are intentionally separate. Nearby manual
    // taps still use the fast-preview lane and burstCount for scheduling, but a
    // looping ribbon is only entered after the OS reports a real key-repeat for
    // a physically held navigation key.
    state.visualBurst = persistentVisualBurst;
    return state;
}

std::size_t WrapBrowseIndex(
    std::size_t currentIndex,
    std::size_t itemCount,
    int direction) noexcept {
    if (itemCount == 0u) return 0u;
    currentIndex %= itemCount;
    if (direction < 0) {
        return currentIndex == 0u ? itemCount - 1u : currentIndex - 1u;
    }
    if (direction > 0) {
        return currentIndex + 1u < itemCount ? currentIndex + 1u : 0u;
    }
    return currentIndex;
}

std::vector<int> BuildDirectionalPrefetchOffsets(
    int direction,
    bool fastBrowse,
    std::size_t normalAhead,
    std::size_t normalBehind,
    std::size_t fastAhead,
    std::size_t fastBehind) {
    const int forward = direction < 0 ? -1 : 1;
    const std::size_t ahead = fastBrowse ? fastAhead : normalAhead;
    const std::size_t behind = fastBrowse ? fastBehind : normalBehind;
    std::vector<int> offsets;
    offsets.reserve(ahead + behind);
    for (std::size_t i = 1; i <= ahead; ++i) offsets.push_back(forward * static_cast<int>(i));
    for (std::size_t i = 1; i <= behind; ++i) offsets.push_back(-forward * static_cast<int>(i));
    return offsets;
}

}  // namespace fasticc
