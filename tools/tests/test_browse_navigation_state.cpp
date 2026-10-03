#include "browse_runtime.h"

#include <cstdlib>
#include <iostream>

namespace {

void Check(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

}  // namespace

int main() {
    using fasticc::RasterViewportReady;
    Check(RasterViewportReady(1600, 1200, 8000, 6000, 1280, 960), "Fit headroom is terminal");
    Check(!RasterViewportReady(720, 540, 8000, 6000, 1280, 960), "FastView remains fallback");
    Check(RasterViewportReady(600, 800, 600, 800, 1280, 960), "small native needs no overscan updecode");
    Check(RasterViewportReady(625, 2500, 2000, 8000, 1920, 2000), "portrait demand uses both axes");
    Check(!RasterViewportReady(1600, 1200, 8000, 6000, 2560, 1920), "resize makes old proxy insufficient");
    Check(!RasterViewportReady(1600, 1200, 0, 0, 1280, 960), "unknown source cannot prove ready");
    Check(!RasterViewportReady(1600, 200, 8000, 6000, 1280, 960), "edge alone cannot prove ready");
    for (unsigned stateBits = 0; stateBits < 32; ++stateBits) {
        const bool ready = (stateBits & 1) != 0;
        const bool neighbours = (stateBits & 2) != 0;
        const bool navigating = (stateBits & 4) != 0;
        const bool foreground = (stateBits & 8) != 0;
        const bool idle = (stateBits & 16) != 0;
        Check(fasticc::CanStartIdleRasterNative(ready, neighbours, navigating, foreground, idle) ==
            (stateBits == 19), "idle Native requires both immediate neighbours and idle resources");
    }
    const auto offsets = fasticc::BuildDirectionalPrefetchOffsets(1, true, 1, 1, 3, 1);
    Check(offsets == std::vector<int>({1, -1, 2, 3}), "both immediate neighbours precede second neighbours");
    fasticc::BrowseNavigationState state{0u, 0, 1, false, false};
    state = fasticc::AdvanceBrowseNavigation(state, 1, 1000u, 300u);
    Check(state.lastDirection == 1, "forward direction must be retained");
    Check(state.burstCount == 1 && state.fast, "first navigation enters bounded fast-preview lane");
    Check(!state.visualBurst, "first navigation must not show continuous-burst visuals");

    state = fasticc::AdvanceBrowseNavigation(state, 1, 1100u, 300u);
    Check(state.burstCount == 2 && state.fast, "second nearby navigation enters fast mode");
    Check(!state.visualBurst,
        "second manual tap must remain one-shot visual feedback, not persistent ribbon");

    state = fasticc::AdvanceBrowseNavigation(state, -1, 1200u, 300u);
    Check(state.lastDirection == -1, "rapid reversal must immediately update direction bias");
    Check(state.burstCount == 3 && state.fast,
        "rapid reversal must remain in the cadence-driven fast burst");
    Check(!state.visualBurst, "rapid manual taps must not synthesize a held-key ribbon");

    state = fasticc::AdvanceBrowseNavigation(state, -1, 1550u, 300u, true);
    Check(state.fast && state.visualBurst,
        "a real held-key repeat must enable persistent ribbon even after the initial repeat delay");

    state = fasticc::AdvanceBrowseNavigation(state, -1, 1590u, 300u, true);
    Check(state.visualBurst, "subsequent held-key repeats keep persistent ribbon active");

    state = fasticc::AdvanceBrowseNavigation(state, 1, 1600u, 300u, false);
    Check(state.lastDirection == 1, "post-settle tap must update direction bias");
    Check(state.fast, "manual navigation remains in the bounded fast-preview lane");
    Check(!state.visualBurst, "a manual tap immediately leaves persistent held-key visuals");

    state = fasticc::AdvanceBrowseNavigation(state, 0, 1900u, 300u);
    Check(state.burstCount == 0 && !state.fast,
        "settle navigation resets burst count and fast mode");
    Check(!state.visualBurst, "settle navigation resets burst visuals");

    std::cout << "PASS: browse navigation state\n";
    return 0;
}
