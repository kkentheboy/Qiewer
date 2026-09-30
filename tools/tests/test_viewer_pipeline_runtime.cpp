#include "../../src/viewer_pipeline_runtime.h"

#include <cstdio>

namespace {
int failures = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #x, __FILE__, __LINE__); ++failures; } } while (false)

void TestIndependentLanes() {
    fasticc::ViewerPipelineRuntime runtime;
    const auto foreground = runtime.Begin(fasticc::ViewerPipelineLane::Foreground, L"a");
    const auto upgrade = runtime.Begin(fasticc::ViewerPipelineLane::Upgrade, L"a");
    const auto prefetch = runtime.Begin(fasticc::ViewerPipelineLane::Prefetch, L"batch:1");
    CHECK(runtime.CanCommit(fasticc::ViewerPipelineLane::Foreground, foreground));
    CHECK(runtime.CanCommit(fasticc::ViewerPipelineLane::Upgrade, upgrade));
    CHECK(runtime.CanCommit(fasticc::ViewerPipelineLane::Prefetch, prefetch));

    const auto foreground2 = runtime.Begin(fasticc::ViewerPipelineLane::Foreground, L"b");
    CHECK(!runtime.CanCommit(fasticc::ViewerPipelineLane::Foreground, foreground));
    CHECK(runtime.CanCommit(fasticc::ViewerPipelineLane::Foreground, foreground2));
    CHECK(runtime.CanCommit(fasticc::ViewerPipelineLane::Upgrade, upgrade));
}

void TestLaneCancellationDoesNotPoisonOthers() {
    fasticc::ViewerPipelineRuntime runtime;
    const auto foreground = runtime.Begin(fasticc::ViewerPipelineLane::Foreground, L"a");
    const auto prefetch = runtime.Begin(fasticc::ViewerPipelineLane::Prefetch, L"batch");
    runtime.Cancel(fasticc::ViewerPipelineLane::Prefetch);
    CHECK(runtime.CanCommit(fasticc::ViewerPipelineLane::Foreground, foreground));
    CHECK(!runtime.CanCommit(fasticc::ViewerPipelineLane::Prefetch, prefetch));
}

void TestWindowLifecycleInvalidatesAllLanes() {
    fasticc::ViewerPipelineRuntime runtime;
    const auto foreground = runtime.Begin(fasticc::ViewerPipelineLane::Foreground, L"a");
    const auto upgrade = runtime.Begin(fasticc::ViewerPipelineLane::Upgrade, L"a");
    runtime.SetClosing(true);
    CHECK(!runtime.CanCommit(fasticc::ViewerPipelineLane::Foreground, foreground));
    CHECK(!runtime.CanCommit(fasticc::ViewerPipelineLane::Upgrade, upgrade));
    CHECK(foreground.cancellation.IsCancelled());
    CHECK(upgrade.cancellation.IsCancelled());
}
}

int main() {
    TestIndependentLanes();
    TestLaneCancellationDoesNotPoisonOthers();
    TestWindowLifecycleInvalidatesAllLanes();
    return failures == 0 ? 0 : 1;
}
