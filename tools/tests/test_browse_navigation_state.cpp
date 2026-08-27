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
    Check(state.burstCount == 1 && !state.fast, "first navigation is not a fast burst");

    state = fasticc::AdvanceBrowseNavigation(state, 1, 1100u, 300u);
    Check(state.burstCount == 2 && state.fast, "second nearby navigation enters fast mode");

    state.fast = false;
    state.burstCount = 0;
    Check(state.lastDirection == 1, "settling a burst must preserve prefetch direction");

    state = fasticc::AdvanceBrowseNavigation(state, -1, 1500u, 300u);
    Check(state.lastDirection == -1, "new direction must become the prefetch direction");
    Check(state.burstCount == 1 && !state.fast, "direction change restarts burst");

    std::cout << "PASS: browse navigation state\n";
    return 0;
}
