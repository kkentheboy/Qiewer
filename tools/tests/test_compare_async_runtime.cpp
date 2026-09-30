#include "../../src/compare_async_runtime.h"

#include <cstdio>

namespace {
int failures = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #x, __FILE__, __LINE__); ++failures; } } while (false)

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
}

int main() {
    TestRolesAndLanesAreIndependent();
    TestCancelAllOnlyCancelsRequestedLane();
    TestClosingInvalidatesEverything();
    return failures == 0 ? 0 : 1;
}
