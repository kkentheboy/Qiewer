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
