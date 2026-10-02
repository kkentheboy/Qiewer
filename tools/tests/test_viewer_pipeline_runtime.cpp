#include "../../src/viewer_pipeline_runtime.h"
#include "../../src/thumbnail_input_policy.h"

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

void TestThumbnailInputDecisions() {
    using Escape = fasticc::ThumbnailEscapeAction;
    CHECK(fasticc::ThumbnailEscapeDecision(true, true, true) == Escape::StopSearch);
    CHECK(fasticc::ThumbnailEscapeDecision(false, true, false) == Escape::ClearQuery);
    CHECK(fasticc::ThumbnailEscapeDecision(false, false, true) == Escape::RevertDraft);
    CHECK(fasticc::ThumbnailEscapeDecision(false, false, false) == Escape::CloseWall);
    const std::vector<std::wstring> candidates{L"a.png", L"b.png", L"c.png"};
    const auto same = [](const auto& a, const auto& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; };
    const auto legal = [](const auto& path) { return path.find(L".png") != std::wstring::npos; };
    const auto target = fasticc::ResolveThumbnailDeleteTarget(std::vector<std::wstring>{L"B.png"}, candidates, same, legal);
    CHECK(target && target->path == L"b.png" && target->neighbor == L"c.png");
    const auto last = fasticc::ResolveThumbnailDeleteTarget(std::vector<std::wstring>{L"c.png"}, candidates, same, legal);
    CHECK(last && last->neighbor == L"b.png");
    CHECK(!fasticc::ResolveThumbnailDeleteTarget(std::vector<std::wstring>{}, candidates, same, legal));
    CHECK(!fasticc::ResolveThumbnailDeleteTarget(std::vector<std::wstring>{L"a.png", L"b.png"}, candidates, same, legal));
    CHECK(!fasticc::ResolveThumbnailDeleteTarget(std::vector<std::wstring>{L"stale.png"}, candidates, same, legal));
    CHECK(!fasticc::ResolveThumbnailDeleteTarget(std::vector<std::wstring>{L"b.txt"}, candidates, same, legal));
    const auto only = fasticc::ResolveThumbnailDeleteTarget(std::vector<std::wstring>{L"a.png"}, std::vector<std::wstring>{L"a.png"}, same, legal);
    CHECK(only && only->neighbor.empty());
}

int main() {
    TestThumbnailInputDecisions();
    TestIndependentLanes();
    TestLaneCancellationDoesNotPoisonOthers();
    TestWindowLifecycleInvalidatesAllLanes();
    return failures == 0 ? 0 : 1;
}
