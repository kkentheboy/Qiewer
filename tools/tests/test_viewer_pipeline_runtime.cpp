#include "../../src/viewer_pipeline_runtime.h"
#include "../../src/image_cache_runtime.h"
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

void TestCrossLaneTicketsRejected() {
    using Lane = fasticc::ViewerPipelineLane;
    fasticc::ViewerPipelineRuntime runtime;
    const Lane lanes[] = {Lane::Foreground, Lane::Upgrade, Lane::Prefetch};
    const fasticc::UiAsyncTicket tickets[] = {
        runtime.Begin(lanes[0], L"same.jpg"),
        runtime.Begin(lanes[1], L"same.jpg"),
        runtime.Begin(lanes[2], L"same.jpg")
    };
    int deliveries = 0;
    for (int i = 0; i < 3; ++i) {
        CHECK(runtime.CanCommit(lanes[i], tickets[i]));
        for (int j = 0; j < 3; ++j) {
            if (i == j) continue;
            CHECK(!runtime.CanCommit(lanes[i], tickets[j]));
            CHECK(!runtime.DeliverIfCurrent(lanes[i], tickets[j],
                [&] { ++deliveries; return true; }));
        }
    }
    CHECK(deliveries == 0);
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

void TestPrefetchRetirementAndHandoffFaults() {
    using Lane = fasticc::ViewerPipelineLane;
    fasticc::ViewerPipelineRuntime pipeline;
    fasticc::ImageCacheRuntime cache;
    const auto pathA = fasticc::LogicalPathKey::PresentationToken(L"handoff:A.jpg");
    const auto epoch = cache.CurrentPrefetchEpoch();

    const auto ticketA = pipeline.Begin(Lane::Prefetch, L"prefetch:A");
    fasticc::PrefetchRequest requestA{
        pathA.DisplayPath(), 720u, false, epoch, false, ticketA, pathA};
    CHECK(cache.QueuePrefetchCandidate(requestA, false, 1u, 8u));

    fasticc::PrefetchRequest activeA;
    CHECK(cache.WaitTakePrefetch(
        activeA,
        [](const fasticc::PrefetchRequest&) { return false; },
        [](const fasticc::PrefetchRequest&) { return true; }));
    CHECK(activeA.key == pathA && cache.TryBeginPrefetch(activeA));
    CHECK(cache.IsPrefetchPathInFlight(pathA, epoch));
    CHECK(cache.IsPrefetchPathAnyEpochInFlight(pathA));

    // A -> B -> A must retire both superseded exact tickets. Returning to A
    // creates a fresh ticket; it must not resurrect the first A completion.
    const auto ticketB = pipeline.Begin(Lane::Prefetch, L"prefetch:B");
    CHECK(!pipeline.CanCommit(Lane::Prefetch, ticketA));
    CHECK(pipeline.CanCommit(Lane::Prefetch, ticketB));
    const auto ticketAAgain = pipeline.Begin(Lane::Prefetch, L"prefetch:A");
    CHECK(!pipeline.CanCommit(Lane::Prefetch, ticketB));
    CHECK(pipeline.CanCommit(Lane::Prefetch, ticketAAgain));

    // Epoch retirement preserves active ownership until the worker unwinds,
    // then releases the exact logical key. No observer may treat the old A as
    // current merely because the path is A again.
    const auto nextEpoch = cache.AdvancePrefetchEpoch();
    cache.ResetPrefetchForNewEpoch(ticketAAgain);
    CHECK(cache.InFlightPrefetchCount() == 1u);
    CHECK(!cache.IsPrefetchPathInFlight(pathA, nextEpoch));
    CHECK(cache.IsPrefetchPathAnyEpochInFlight(pathA));
    cache.CompletePrefetchInFlight(pathA, epoch);
    CHECK(cache.InFlightPrefetchCount() == 0u);
    CHECK(!cache.IsPrefetchPathAnyEpochInFlight(pathA));

    // A failed post is a transport failure, not an implicit owner terminal:
    // the exact current request remains current until its owner retires it.
    bool postAttempted = false;
    CHECK(!pipeline.DeliverIfCurrent(Lane::Prefetch, ticketAAgain, [&]() {
        postAttempted = true;
        return false;
    }));
    CHECK(postAttempted && pipeline.CanCommit(Lane::Prefetch, ticketAAgain));
    pipeline.Cancel(Lane::Prefetch);
    CHECK(!pipeline.CanCommit(Lane::Prefetch, ticketAAgain));

    // A may be queued again only with the new epoch and a new owner ticket;
    // the old in-flight key cannot block or satisfy this replacement.
    const auto replacementEpoch = cache.CurrentPrefetchEpoch();
    const auto replacementTicket = pipeline.Begin(Lane::Prefetch, L"prefetch:A");
    fasticc::PrefetchRequest replacementA{
        pathA.DisplayPath(), 720u, false, replacementEpoch, false,
        replacementTicket, pathA};
    CHECK(cache.QueuePrefetchCandidate(replacementA, false, 2u, 8u));
    CHECK(pipeline.CanCommit(Lane::Prefetch, replacementTicket));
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

void TestThumbnailSharedMechanics() {
    // 1. CalculateVisibleThumbnailPrefetchEnd
    CHECK(fasticc::CalculateVisibleThumbnailPrefetchEnd(10, 2, 4, 2) == 8);
    CHECK(fasticc::CalculateVisibleThumbnailPrefetchEnd(5, 2, 4, 2) == 5);
    CHECK(fasticc::CalculateVisibleThumbnailPrefetchEnd(10, 2, 4, 0) == 6);

    // 2. CollectVisibleThumbnailPaths
    const std::vector<std::wstring> candidateFiles{L"img0.jpg", L"img1.jpg", L"img2.jpg"};
    const auto paths = fasticc::CollectVisibleThumbnailPaths(
        0, 4, 2, candidateFiles.size(),
        [&](std::size_t ordinal) { return candidateFiles[ordinal]; });
    CHECK(paths.size() == 2u);
    CHECK(paths[0] == L"img0.jpg");
    CHECK(paths[1] == L"img1.jpg");

    // Range exceeding candidate count
    const auto pathsCapped = fasticc::CollectVisibleThumbnailPaths(
        2, 10, 2, candidateFiles.size(),
        [&](std::size_t ordinal) { return candidateFiles[ordinal]; });
    CHECK(pathsCapped.size() == 3u);
    CHECK(pathsCapped[2] == L"img2.jpg");

    // 3. ThumbnailItemAtPoint
    struct SimpleRect { float left, top, right, bottom; };
    const auto cellRect = [](std::size_t visible) -> SimpleRect {
        const float x = static_cast<float>(visible % 2u) * 50.0f;
        const float y = static_cast<float>(visible / 2u) * 50.0f;
        return SimpleRect{x, y, x + 40.0f, y + 40.0f};
    };
    const auto inside = [](const SimpleRect& r, float px, float py) {
        return px >= r.left && px <= r.right && py >= r.top && py <= r.bottom;
    };
    // Visible capacity 4, first item 10, point (60, 10) hits visible 1 -> item 11
    const auto hitItem = fasticc::ThumbnailItemAtPoint(10, 4, 20, 60.0f, 10.0f, cellRect, inside);
    CHECK(hitItem && *hitItem == 11u);
    // Point (45, 10) falls in the gap
    const auto missItem = fasticc::ThumbnailItemAtPoint(10, 4, 20, 45.0f, 10.0f, cellRect, inside);
    CHECK(!missItem);

    // 4. ThumbnailGestureFromModifiers
    using Gesture = fasticc::ThumbnailSelectionGesture;
    CHECK(fasticc::ThumbnailGestureFromModifiers(false, false) == Gesture::Single);
    CHECK(fasticc::ThumbnailGestureFromModifiers(true, false) == Gesture::Toggle);
    CHECK(fasticc::ThumbnailGestureFromModifiers(false, true) == Gesture::Extend);
    CHECK(fasticc::ThumbnailGestureFromModifiers(true, true) == Gesture::Extend);

    // 5. ApplyThumbnailSelection
    std::vector<std::wstring> selection;
    std::optional<std::size_t> anchor;
    const std::vector<std::wstring> items{L"0.png", L"1.png", L"2.png", L"3.png"};
    const auto resolvePath = [&](std::size_t i) -> std::optional<std::wstring> {
        if (i < items.size()) return items[i];
        return std::nullopt;
    };
    const auto samePath = [](const std::wstring& a, const std::wstring& b) { return a == b; };

    // Single
    fasticc::ApplyThumbnailSelection(selection, anchor, Gesture::Single, 1, resolvePath, samePath);
    CHECK(selection.size() == 1u && selection[0] == L"1.png" && anchor && *anchor == 1u);

    // Toggle (add)
    fasticc::ApplyThumbnailSelection(selection, anchor, Gesture::Toggle, 3, resolvePath, samePath);
    CHECK(selection.size() == 2u && selection[1] == L"3.png" && anchor && *anchor == 3u);

    // Toggle (remove)
    fasticc::ApplyThumbnailSelection(selection, anchor, Gesture::Toggle, 1, resolvePath, samePath);
    CHECK(selection.size() == 1u && selection[0] == L"3.png");

    // Extend from anchor 3 to 1
    anchor = 3u;
    fasticc::ApplyThumbnailSelection(selection, anchor, Gesture::Extend, 1, resolvePath, samePath);
    CHECK(selection.size() == 3u);
    CHECK(selection[0] == L"1.png" && selection[1] == L"2.png" && selection[2] == L"3.png");

    // 6. HandleThumbnailChromeClick
    struct DummyChrome {
        SimpleRect sidebarToggle{0, 0, 10, 10};
        SimpleRect backButton{10, 0, 20, 10};
        SimpleRect forwardButton{20, 0, 30, 10};
        SimpleRect refreshButton{30, 0, 40, 10};
        SimpleRect searchButton{40, 0, 50, 10};
        SimpleRect searchRecursiveToggle{50, 0, 60, 10};
        SimpleRect searchClearButton{60, 0, 70, 10};
        SimpleRect searchField{70, 0, 100, 10};
        SimpleRect quickTimeButton{300, 0, 310, 10};
        SimpleRect quickSizeButton{310, 0, 320, 10};
        SimpleRect quickResButton{320, 0, 330, 10};
        SimpleRect addressBar{100, 0, 200, 10};
        SimpleRect compareButton{200, 0, 210, 10};
        SimpleRect collageButton{};
        SimpleRect filterButton{210, 0, 220, 10};
        SimpleRect filterResetButton{220, 0, 230, 10};
        SimpleRect sortButton{230, 0, 240, 10};
        SimpleRect sortAscendingButton{240, 0, 250, 10};
        SimpleRect sortDescendingButton{250, 0, 260, 10};
        SimpleRect similarityButton{260, 0, 270, 10};
        SimpleRect sizeLargeButton{270, 0, 280, 10};
        SimpleRect sizeMediumButton{280, 0, 290, 10};
        SimpleRect sizeSmallButton{290, 0, 300, 10};
        SimpleRect popupPanel{200, 20, 300, 100};
        SimpleRect sidebar{0, 20, 100, 200};
        SimpleRect topBar{0, 0, 500, 20};
    };
    DummyChrome dummy{};
    fasticc::ThumbnailChromeHitState hitState{};
    const auto hitDummy = [&](const SimpleRect& r) {
        return inside(r, 65.0f, 5.0f); // point at searchClearButton
    };
    const auto hitAt = [&](float x, float y) {
        return [&, x, y](const SimpleRect& r) { return inside(r, x, y); };
    };
    // Without draft query, searchClearButton does not hit, falls back to topBar
    CHECK(fasticc::HandleThumbnailChromeClick(dummy, 65.0f, 5.0f, hitState, hitDummy) == fasticc::ThumbnailChromeHitAction::TopBarConsumed);
    // With draft query, it hits SearchClear
    hitState.hasDraftQuery = true;
    CHECK(fasticc::HandleThumbnailChromeClick(dummy, 65.0f, 5.0f, hitState, hitDummy) == fasticc::ThumbnailChromeHitAction::SearchClear);

    // Quick filter buttons are distinct hit targets between search and filter controls.
    CHECK(fasticc::HandleThumbnailChromeClick(dummy, 305.0f, 5.0f, hitState, hitAt(305.0f, 5.0f)) == fasticc::ThumbnailChromeHitAction::QuickTimeButton);
    CHECK(fasticc::HandleThumbnailChromeClick(dummy, 315.0f, 5.0f, hitState, hitAt(315.0f, 5.0f)) == fasticc::ThumbnailChromeHitAction::QuickSizeButton);
    CHECK(fasticc::HandleThumbnailChromeClick(dummy, 325.0f, 5.0f, hitState, hitAt(325.0f, 5.0f)) == fasticc::ThumbnailChromeHitAction::QuickResButton);

    // Search controls retain priority over quick filters, which retain priority over the general filter button.
    DummyChrome searchOverlap = dummy;
    searchOverlap.searchField = searchOverlap.quickTimeButton;
    CHECK(fasticc::HandleThumbnailChromeClick(
        searchOverlap, 305.0f, 5.0f, hitState, hitAt(305.0f, 5.0f)) == fasticc::ThumbnailChromeHitAction::SearchField);
    DummyChrome filterOverlap = dummy;
    filterOverlap.quickResButton = filterOverlap.filterButton;
    CHECK(fasticc::HandleThumbnailChromeClick(
        filterOverlap, 215.0f, 5.0f, hitState, hitAt(215.0f, 5.0f)) == fasticc::ThumbnailChromeHitAction::QuickResButton);

    // FilterReset requires hasActiveFilters
    const auto hitFilterReset = [&](const SimpleRect& r) { return inside(r, 225.0f, 5.0f); };
    CHECK(fasticc::HandleThumbnailChromeClick(dummy, 225.0f, 5.0f, hitState, hitFilterReset) == fasticc::ThumbnailChromeHitAction::TopBarConsumed);
    hitState.hasActiveFilters = true;
    CHECK(fasticc::HandleThumbnailChromeClick(dummy, 225.0f, 5.0f, hitState, hitFilterReset) == fasticc::ThumbnailChromeHitAction::FilterReset);

    // Size preset buttons
    CHECK(fasticc::HandleThumbnailChromeClick(dummy, 275.0f, 5.0f, hitState, [&](const SimpleRect& r) { return inside(r, 275.0f, 5.0f); }) == fasticc::ThumbnailChromeHitAction::SizeLarge);
    CHECK(fasticc::HandleThumbnailChromeClick(dummy, 285.0f, 5.0f, hitState, [&](const SimpleRect& r) { return inside(r, 285.0f, 5.0f); }) == fasticc::ThumbnailChromeHitAction::SizeMedium);
    CHECK(fasticc::HandleThumbnailChromeClick(dummy, 295.0f, 5.0f, hitState, [&](const SimpleRect& r) { return inside(r, 295.0f, 5.0f); }) == fasticc::ThumbnailChromeHitAction::SizeSmall);

    // Popup clicks
    hitState.filterExpanded = true;
    const auto hitPopup = [&](const SimpleRect& r) {
        return inside(r, 250.0f, 50.0f); // inside popupPanel
    };
    CHECK(fasticc::HandleThumbnailChromeClick(dummy, 250.0f, 50.0f, hitState, hitPopup) == fasticc::ThumbnailChromeHitAction::FilterPanel);
    hitState.filterExpanded = false;
    hitState.quickFilterExpanded = true;
    CHECK(fasticc::HandleThumbnailChromeClick(dummy, 250.0f, 50.0f, hitState, hitPopup) == fasticc::ThumbnailChromeHitAction::QuickFilterPanel);
}

int main() {
    TestThumbnailInputDecisions();
    TestThumbnailSharedMechanics();
    TestIndependentLanes();
    TestCrossLaneTicketsRejected();
    TestLaneCancellationDoesNotPoisonOthers();
    TestWindowLifecycleInvalidatesAllLanes();
    TestPrefetchRetirementAndHandoffFaults();
    return failures == 0 ? 0 : 1;
}
