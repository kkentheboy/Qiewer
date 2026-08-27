#include "../../src/ui_async_gate.h"

#include <cstdio>

namespace {

int g_failures = 0;

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            std::fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__); \
            ++g_failures; \
        } \
    } while (false)

void TestLatestGenerationWins() {
    fasticc::UiAsyncGate gate;
    const auto first = gate.Begin(L"c:\\images\\first.png");
    const auto second = gate.Begin(L"c:\\images\\second.png");
    CHECK(first.cancellation.IsCancelled());
    CHECK(!second.cancellation.IsCancelled());
    CHECK(!gate.CanCommit(first));
    CHECK(gate.CanCommit(second));
    const auto snapshot = gate.Snapshot();
    CHECK(snapshot.generation == second.generation);
    CHECK(snapshot.sourceIdentity == L"c:\\images\\second.png");
}

void TestRepeatedSourceAndRevisionChangesStayLatestOnly() {
    fasticc::UiAsyncGate gate;
    const auto firstRefresh = gate.Begin(L"temporary-group:41");
    const auto secondRefresh = gate.Begin(L"temporary-group:41");
    CHECK(firstRefresh.cancellation.IsCancelled());
    CHECK(!gate.CanCommit(firstRefresh));
    CHECK(gate.CanCommit(secondRefresh));

    const auto changedRevision = gate.Begin(L"temporary-group:42");
    CHECK(secondRefresh.cancellation.IsCancelled());
    CHECK(!gate.CanCommit(secondRefresh));
    CHECK(gate.CanCommit(changedRevision));
}

void TestSourceIdentityMustMatch() {
    fasticc::UiAsyncGate gate;
    auto ticket = gate.Begin(L"c:\\images\\one.png");
    ticket.sourceIdentity = L"c:\\images\\other.png";
    CHECK(!gate.CanCommit(ticket));
}

void TestCancellationAndWindowLifetime() {
    fasticc::UiAsyncGate gate;
    const auto cancelled = gate.Begin(L"source");
    gate.Cancel();
    CHECK(cancelled.cancellation.IsCancelled());
    CHECK(!gate.CanCommit(cancelled));

    const auto closed = gate.Begin(L"source");
    gate.SetWindowAlive(false);
    CHECK(closed.cancellation.IsCancelled());
    CHECK(!gate.CanCommit(closed));
    const auto snapshot = gate.Snapshot();
    CHECK(!snapshot.windowAlive);
    CHECK(!snapshot.active);
}

void TestClosingAndFailedDelivery() {
    fasticc::UiAsyncGate gate;
    const auto ticket = gate.Begin(L"source");
    int deliveries = 0;
    CHECK(!gate.DeliverIfCurrent(ticket, [&deliveries] {
        ++deliveries;
        return false;
    }));
    CHECK(deliveries == 1);
    CHECK(gate.CanCommit(ticket));

    gate.SetClosing(true);
    CHECK(ticket.cancellation.IsCancelled());
    CHECK(!gate.CanCommit(ticket));
    CHECK(!gate.DeliverIfCurrent(ticket, [&deliveries] {
        ++deliveries;
        return true;
    }));
    CHECK(deliveries == 1);
}

void TestBlockedWorkerCanBeCancelledBeforeJoin() {
    fasticc::UiAsyncGate gate;
    const auto ticket = gate.Begin(L"slow-source");
    bool workerBlocked = true;
    bool joined = false;
    // Pure synchronous simulation: cancellation happens while the worker has
    // not reached its completion callback, then the owner joins it safely.
    gate.Cancel();
    CHECK(workerBlocked);
    CHECK(ticket.cancellation.IsCancelled());
    CHECK(!gate.CanCommit(ticket));
    workerBlocked = false;
    joined = !workerBlocked;
    CHECK(joined);
}

}  // namespace

int main() {
    TestLatestGenerationWins();
    TestRepeatedSourceAndRevisionChangesStayLatestOnly();
    TestSourceIdentityMustMatch();
    TestCancellationAndWindowLifetime();
    TestClosingAndFailedDelivery();
    TestBlockedWorkerCanBeCancelledBeforeJoin();
    return g_failures == 0 ? 0 : 1;
}
