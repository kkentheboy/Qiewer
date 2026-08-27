#include "async_lifecycle.h"
#include "ui_async_gate.h"

#include <array>
#include <cstdlib>
#include <iostream>

namespace {

struct FakeOwner {
    bool closing = false;
    bool windowAlive = true;
    int closingCalls = 0;
    int aliveCalls = 0;

    void SetClosing(bool value) {
        closing = value;
        ++closingCalls;
    }
    void SetWindowAlive(bool value) {
        windowAlive = value;
        ++aliveCalls;
    }
};

void Check(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

}  // namespace

int main() {
    FakeOwner one;
    std::array<FakeOwner, 2> lanes{};
    fasticc::UiAsyncGate realGate;
    const auto ticket = realGate.Begin(L"source");

    fasticc::CloseAsyncOwners(one, lanes, realGate);

    Check(one.closing && !one.windowAlive, "single owner must close");
    Check(one.closingCalls == 1 && one.aliveCalls == 1, "single owner called exactly once");
    for (const auto& lane : lanes) {
        Check(lane.closing && !lane.windowAlive, "array lane must close");
        Check(lane.closingCalls == 1 && lane.aliveCalls == 1, "array lane called exactly once");
    }
    Check(!realGate.CanCommit(ticket), "real async gate ticket must be invalid after shutdown");

    std::cout << "PASS: async lifecycle\n";
    return 0;
}
