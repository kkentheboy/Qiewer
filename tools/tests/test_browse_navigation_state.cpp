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
    fasticc::BrowseNavigationState state{0u, 0, 1, false};
    state = fasticc::AdvanceBrowseNavigation(state, 1, 1000u, 300u);
    Check(state.lastDirection == 1, "forward direction must be retained");
    Check(state.burstCount == 1 && state.fast, "first navigation enters bounded fast-preview lane");

    state = fasticc::AdvanceBrowseNavigation(state, 1, 1100u, 300u);
    Check(state.burstCount == 2 && state.fast, "second nearby navigation enters fast mode");

    state = fasticc::AdvanceBrowseNavigation(state, -1, 1200u, 300u);
    Check(state.lastDirection == -1, "rapid reversal must immediately update direction bias");
    Check(state.burstCount == 3 && state.fast,
        "rapid reversal must remain in the cadence-driven fast burst");

    state = fasticc::AdvanceBrowseNavigation(state, 1, 1600u, 300u);
    Check(state.lastDirection == 1, "post-settle tap must update direction bias");
    Check(state.burstCount == 1 && state.fast,
        "direction reversal after the cadence window enters bounded fast-preview lane");

    state = fasticc::AdvanceBrowseNavigation(state, 0, 1900u, 300u);
    Check(state.burstCount == 0 && !state.fast,
        "settle navigation resets burst count and fast mode");

    std::cout << "PASS: browse navigation state\n";
    return 0;
}
