#include "../../src/compare_async_runtime.h"

#include <cstdio>

namespace {
int failures = 0;
#define CHECK(x, ...) do { if (!(x)) { std::fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #x, __FILE__, __LINE__); ++failures; } } while (false)

void TestRolesAndLanesAreIndependent() {
    fasticc::CompareAsyncRuntime runtime;
    const auto aLoad = runtime.Begin(0u, fasticc::CompareAsyncLane::Load, L"a");
    const auto bLoad = runtime.Begin(1u, fasticc::CompareAsyncLane::Load, L"b");
    const auto aUpgrade = runtime.Begin(0u, fasticc::CompareAsyncLane::Upgrade, L"a");
    runtime.Cancel(0u, fasticc::CompareAsyncLane::Load);
    CHECK(!runtime.CanCommit(0u, fasticc::CompareAsyncLane::Load, aLoad));
    CHECK(runtime.CanCommit(1u, fasticc::CompareAsyncLane::Load, bLoad));
    CHECK(runtime.CanCommit(0u, fasticc::CompareAsyncLane::Upgrade, aUpgrade));
}

void TestCancelAllOnlyCancelsRequestedLane() {
    fasticc::CompareAsyncRuntime runtime;
    const auto load = runtime.Begin(2u, fasticc::CompareAsyncLane::Load, L"x");
    const auto upgrade = runtime.Begin(2u, fasticc::CompareAsyncLane::Upgrade, L"x");
    runtime.CancelAll(fasticc::CompareAsyncLane::Load);
    CHECK(!runtime.CanCommit(2u, fasticc::CompareAsyncLane::Load, load));
    CHECK(runtime.CanCommit(2u, fasticc::CompareAsyncLane::Upgrade, upgrade));
}

void TestClosingInvalidatesEverything() {
    fasticc::CompareAsyncRuntime runtime;
    const auto a = runtime.Begin(0u, fasticc::CompareAsyncLane::Load, L"a");
    const auto b = runtime.Begin(3u, fasticc::CompareAsyncLane::Upgrade, L"b");
    runtime.SetClosing(true);
    CHECK(!runtime.CanCommit(0u, fasticc::CompareAsyncLane::Load, a));
    CHECK(!runtime.CanCommit(3u, fasticc::CompareAsyncLane::Upgrade, b));
}

void TestUpgradeDeliveryFailureIsOwnerSettled() {
    fasticc::CompareAsyncRuntime runtime;
    const auto first = runtime.Begin(0u, fasticc::CompareAsyncLane::Upgrade, L"first");
    const auto second = runtime.Begin(1u, fasticc::CompareAsyncLane::Upgrade, L"second");

    CHECK(!runtime.HasDeliveryFailure(fasticc::CompareAsyncLane::Upgrade),
          "upgrade failure mailbox should start empty");
    CHECK(runtime.RecordDeliveryFailure(0u, fasticc::CompareAsyncLane::Upgrade, first),
          "current failed delivery should enter the owner mailbox");
    CHECK(runtime.HasDeliveryFailure(0u, fasticc::CompareAsyncLane::Upgrade),
          "recorded upgrade failure should be observable without consuming");
    CHECK(runtime.HasDeliveryFailure(fasticc::CompareAsyncLane::Upgrade),
          "lane-wide upgrade failure query should reflect pending role failure");
    CHECK(!runtime.HasDeliveryFailure(1u, fasticc::CompareAsyncLane::Upgrade),
          "unrelated role should report no delivery failure");
    CHECK(!runtime.HasDeliveryFailure(fasticc::CompareAsyncLane::Load),
          "unrelated lane should report no delivery failure");
    const auto settled = runtime.TakeDeliveryFailure(0u, fasticc::CompareAsyncLane::Upgrade);
    CHECK(settled && settled->generation == first.generation,
          "owner should take exactly the failed upgrade ticket");
    CHECK(!runtime.HasDeliveryFailure(fasticc::CompareAsyncLane::Upgrade),
          "taking delivery failure should clear read-only liveness query");
    CHECK(!runtime.TakeDeliveryFailure(0u, fasticc::CompareAsyncLane::Upgrade),
          "delivery failure mailbox should transfer a ticket once");
    CHECK(runtime.CanCommit(1u, fasticc::CompareAsyncLane::Upgrade, second),
          "settling one failed slot must leave another upgrade slot current");

    const auto stale = runtime.Begin(0u, fasticc::CompareAsyncLane::Upgrade, L"new");
    CHECK(!runtime.RecordDeliveryFailure(0u, fasticc::CompareAsyncLane::Upgrade, first),
          "stale failed delivery must not enter the owner mailbox");
    CHECK(!runtime.HasDeliveryFailure(fasticc::CompareAsyncLane::Upgrade),
          "rejected stale delivery failure must not activate liveness query");
    CHECK(runtime.CanCommit(0u, fasticc::CompareAsyncLane::Upgrade, stale),
          "newer upgrade ticket must remain committable after stale failure");

    CHECK(runtime.RecordDeliveryFailure(0u, fasticc::CompareAsyncLane::Upgrade, stale),
          "current ticket should record delivery failure");
    CHECK(runtime.HasDeliveryFailure(fasticc::CompareAsyncLane::Upgrade),
          "recorded failure should be visible before cancel");
    runtime.Cancel(0u, fasticc::CompareAsyncLane::Upgrade);
    CHECK(!runtime.HasDeliveryFailure(fasticc::CompareAsyncLane::Upgrade),
          "cancelling role should clear delivery failure liveness");
}
}

int main() {
    TestRolesAndLanesAreIndependent();
    TestCancelAllOnlyCancelsRequestedLane();
    TestClosingInvalidatesEverything();
    TestUpgradeDeliveryFailureIsOwnerSettled();
    return failures == 0 ? 0 : 1;
}
