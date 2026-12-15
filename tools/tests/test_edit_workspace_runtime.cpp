#include "edit_workspace_runtime.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <future>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>

namespace {

void Check(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

bool WaitFor(const std::function<bool()>& predicate,
    std::chrono::milliseconds timeout = std::chrono::milliseconds(2000)) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!predicate()) {
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

void TestLatestPreviewWorkerReplacesPendingMoveOnlyTask() {
    fasticc::EditWorkspaceRuntime runtime;
    std::promise<void> firstStarted;
    std::promise<void> releaseFirst;
    auto firstStartedFuture = firstStarted.get_future();
    auto releaseFirstFuture = releaseFirst.get_future();
    std::atomic<int> firstRan{0};
    std::atomic<int> replacedRan{0};
    std::atomic<int> latestRan{0};

    runtime.StartLatestPreviewWorker([
        started = std::move(firstStarted), releaseFuture = std::move(releaseFirstFuture),
        &firstRan]() mutable {
        started.set_value();
        releaseFuture.wait();
        ++firstRan;
    });
    Check(firstStartedFuture.wait_for(std::chrono::seconds(2)) == std::future_status::ready,
        "latest worker should start the first move-only task");

    auto moveOnlyMarker = std::make_unique<int>(7);
    runtime.StartLatestPreviewWorker([
        marker = std::move(moveOnlyMarker), &replacedRan]() mutable {
        ++replacedRan;
        (void)marker;
    });
    runtime.StartLatestPreviewWorker([&latestRan]() { ++latestRan; });
    releaseFirst.set_value();
    Check(WaitFor([&] { return latestRan.load() == 1; }),
        "latest worker should run the replacement task");
    Check(firstRan.load() == 1 && replacedRan.load() == 0 && latestRan.load() == 1,
        "pending preview work should be latest-only while the first task runs");
    runtime.JoinRecipePreviewWorkers();
}

void TestLatestPreviewWorkerReplacesTwoHundredPendingTasks() {
    fasticc::EditWorkspaceRuntime runtime;
    std::promise<void> firstStarted;
    std::promise<void> releaseFirst;
    auto firstStartedFuture = firstStarted.get_future();
    auto releaseFirstFuture = releaseFirst.get_future();
    std::atomic<int> olderRan{0};
    std::atomic<int> latestRan{0};

    runtime.StartLatestPreviewWorker([
        started = std::move(firstStarted), releaseFuture = std::move(releaseFirstFuture)]() mutable {
        started.set_value();
        releaseFuture.wait();
    });
    Check(firstStartedFuture.wait_for(std::chrono::seconds(2)) == std::future_status::ready,
        "latest worker should start before the 200-task replacement burst");

    for (int index = 0; index < 200; ++index) {
        runtime.StartLatestPreviewWorker([index, &olderRan, &latestRan]() {
            if (index == 199) ++latestRan;
            else ++olderRan;
        });
    }
    releaseFirst.set_value();
    Check(WaitFor([&] { return latestRan.load() == 1; }),
        "latest worker should retain the final task from a 200-task burst");
    Check(olderRan.load() == 0 && latestRan.load() == 1,
        "latest worker should drop every superseded pending closure");
    runtime.JoinRecipePreviewWorkers();
}

void TestLatestPreviewWorkerCancelClearsPending() {
    fasticc::EditWorkspaceRuntime runtime;
    std::promise<void> firstStarted;
    std::promise<void> releaseFirst;
    auto firstStartedFuture = firstStarted.get_future();
    auto releaseFirstFuture = releaseFirst.get_future();
    std::atomic<int> firstRan{0};
    std::atomic<int> cancelledPendingRan{0};

    runtime.StartLatestPreviewWorker([
        started = std::move(firstStarted), releaseFuture = std::move(releaseFirstFuture),
        &firstRan]() mutable {
        started.set_value();
        releaseFuture.wait();
        ++firstRan;
    });
    Check(firstStartedFuture.wait_for(std::chrono::seconds(2)) == std::future_status::ready,
        "latest worker should start before pending cancellation");
    runtime.StartLatestPreviewWorker([&cancelledPendingRan]() { ++cancelledPendingRan; });
    runtime.CancelRestoreRequest();
    releaseFirst.set_value();
    Check(WaitFor([&] { return firstRan.load() == 1; }),
        "running preview task should finish after cancellation is observed by its owner");
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    Check(cancelledPendingRan.load() == 0,
        "CancelRestoreRequest should clear a not-yet-started preview closure");
    runtime.JoinRecipePreviewWorkers();
}

void TestLatestPreviewWorkerSetClosingAndResetClearPending() {
    auto run = [](bool reset) {
        fasticc::EditWorkspaceRuntime runtime;
        std::promise<void> firstStarted;
        std::promise<void> releaseFirst;
        auto firstStartedFuture = firstStarted.get_future();
        auto releaseFirstFuture = releaseFirst.get_future();
        std::atomic<int> pendingRan{0};
        runtime.StartLatestPreviewWorker([
            started = std::move(firstStarted), releaseFuture = std::move(releaseFirstFuture)]() mutable {
            started.set_value();
            releaseFuture.wait();
        });
        Check(firstStartedFuture.wait_for(std::chrono::seconds(2)) == std::future_status::ready,
            "latest worker should start before lifecycle cancellation");
        runtime.StartLatestPreviewWorker([&pendingRan]() { ++pendingRan; });
        if (reset) {
            (void)runtime.ResetWorkspace();
        } else {
            runtime.SetClosing(true);
        }
        releaseFirst.set_value();
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        Check(pendingRan.load() == 0,
            reset ? "ResetWorkspace should clear pending preview work"
                  : "SetClosing should clear pending preview work");
        runtime.JoinRecipePreviewWorkers();
    };
    run(false);
    run(true);
}

void TestLatestPreviewWorkerSurvivesUnexpectedException() {
    fasticc::EditWorkspaceRuntime runtime;
    std::promise<void> throwingStarted;
    auto throwingStartedFuture = throwingStarted.get_future();
    runtime.StartLatestPreviewWorker([
        started = std::move(throwingStarted)]() mutable {
        started.set_value();
        throw std::runtime_error("preview task failure");
    });
    Check(throwingStartedFuture.wait_for(std::chrono::seconds(2)) == std::future_status::ready,
        "latest worker should enter the exception test task");
    std::promise<void> completed;
    auto completedFuture = completed.get_future();
    runtime.StartLatestPreviewWorker([completed = std::move(completed)]() mutable {
        completed.set_value();
    });
    Check(completedFuture.wait_for(std::chrono::seconds(2)) == std::future_status::ready,
        "latest worker should remain usable after an unexpected task exception");
    runtime.JoinRecipePreviewWorkers();
}

void TestPreviewJoinRetainsOpenAdmissionAndRespectsClose() {
    fasticc::EditWorkspaceRuntime runtime;
    std::atomic<int> completed{0};
    runtime.StartLatestPreviewWorker([&] { ++completed; });
    Check(WaitFor([&] { return completed.load() == 1; }),
        "first preview should finish before joining its executor");
    runtime.JoinRecipePreviewWorkers();
    runtime.StartLatestPreviewWorker([&] { ++completed; });
    runtime.StartRecipePreviewWorker([&] { ++completed; });
    Check(WaitFor([&] { return completed.load() == 3; }),
        "joining an open owner must permit later latest and recipe work");
    runtime.SetClosing(true);
    runtime.JoinRecipePreviewWorkers();
    runtime.StartLatestPreviewWorker([&] { completed += 100; });
    runtime.StartRecipePreviewWorker([&] { completed += 100; });
    runtime.JoinRecipePreviewWorkers();
    Check(completed.load() == 3,
        "joining a closed owner must never reopen either executor admission");
}

void TestRunningPreviewYieldsToNewerRequestInSameGesture() {
    fasticc::EditWorkspaceRuntime runtime;
    const auto epoch = runtime.BeginPreviewInteraction();
    const auto old = runtime.BeginRestoreRequest();
    std::promise<void> entered;
    auto enteredFuture = entered.get_future();
    std::atomic<bool> cancelled{false}, newestRan{false};
    runtime.StartLatestPreviewWorker([&] {
        entered.set_value();
        while (runtime.IsPreviewWorkCurrent(old, epoch)) std::this_thread::yield();
        cancelled.store(true);
    });
    Check(enteredFuture.wait_for(std::chrono::seconds(2)) == std::future_status::ready,
        "running preview must enter before replacement");
    const auto newest = runtime.BeginRestoreRequest();
    Check(runtime.IsPreviewInteractionCurrent(epoch) && !runtime.IsPreviewWorkCurrent(old, epoch),
        "new request cancels running pixels without ending gesture");
    runtime.StartLatestPreviewWorker([&] { newestRan.store(runtime.IsPreviewWorkCurrent(newest, epoch)); });
    Check(WaitFor([&] { return cancelled.load() && newestRan.load(); }),
        "serial worker must yield to the newest request without a manual release");
    runtime.EndPreviewInteraction();
    Check(!runtime.IsPreviewWorkCurrent(newest, epoch), "mouse-up cancels final interactive work");
    runtime.JoinRecipePreviewWorkers();
}

void TestPreviewInteractionEpochAndCacheBarrier() {
    fasticc::EditWorkspaceRuntime runtime;
    auto original = std::make_shared<fasticc::DecodedImage>();
    original->width = original->height = 1u;
    original->srgbPixels = {1u, 2u, 3u, 255u};
    Check(runtime.BeginWorkspace(original, L"interactive.png", {}),
        "interaction test should own an edit workspace");

    const auto contextEpoch = runtime.ContextEpoch();
    const auto documentId = runtime.Document().Id();
    const auto sourceIdentity = runtime.SourceIdentity();
    const auto firstInteraction = runtime.BeginPreviewInteraction();
    Check(firstInteraction != 0u &&
              runtime.IsPreviewInteractionCurrent(firstInteraction),
        "BeginPreviewInteraction should publish an active epoch");

    const auto first = runtime.BeginRestoreRequest(contextEpoch);
    Check(runtime.IsPreviewInteractionCurrent(firstInteraction),
        "BeginRestoreRequest must not end an active interaction");
    Check(runtime.CanCommitInteractivePreview(first, firstInteraction,
              L"interactive.png", sourceIdentity, documentId, contextEpoch),
        "first interactive request should be committable");
    runtime.MarkPreviewPresented(first);

    const auto second = runtime.BeginRestoreRequest(contextEpoch);
    // The first request is a real historical snapshot from this gesture; it
    // remains admissible until a newer snapshot has actually been presented.
    Check(runtime.CanCommitInteractivePreview(first, firstInteraction,
              L"interactive.png", sourceIdentity, documentId, contextEpoch),
        "same-epoch historical state should remain admissible before newer presentation");
    Check(runtime.CanCommitInteractivePreview(second, firstInteraction,
              L"interactive.png", sourceIdentity, documentId, contextEpoch),
        "newer same-epoch request should be committable");
    runtime.MarkPreviewPresented(second);
    Check(!runtime.CanCommitInteractivePreview(first, firstInteraction,
              L"interactive.png", sourceIdentity, documentId, contextEpoch),
        "a request older than the latest presented frame must be rejected");

    runtime.EndPreviewInteraction();
    Check(runtime.CurrentPreviewInteraction() == 0u &&
              !runtime.IsPreviewInteractionCurrent(firstInteraction),
        "EndPreviewInteraction should invalidate the old gesture epoch");
    const auto secondInteraction = runtime.BeginPreviewInteraction();
    Check(secondInteraction != firstInteraction &&
              runtime.IsPreviewInteractionCurrent(secondInteraction),
        "a new gesture should receive a distinct active epoch");

    const auto cacheRequest = runtime.BeginRestoreRequest(contextEpoch);
    Check(runtime.CanCommitInteractivePreview(cacheRequest, secondInteraction,
              L"interactive.png", sourceIdentity, documentId, contextEpoch),
        "cache-barrier request should initially be committable");
    runtime.CancelPreviewRequest();
    Check(runtime.IsPreviewInteractionCurrent(secondInteraction),
        "CancelPreviewRequest must not end an active gesture");
    Check(!runtime.CanCommitInteractivePreview(cacheRequest, secondInteraction,
              L"interactive.png", sourceIdentity, documentId, contextEpoch),
        "cache cancellation must reject a late frame from the retired request");

    const auto afterCache = runtime.BeginRestoreRequest(contextEpoch);
    Check(afterCache.requestId == cacheRequest.requestId + 1u,
        "the next request should exactly cross the cache cancellation barrier");
    Check(runtime.CanCommitInteractivePreview(afterCache, secondInteraction,
              L"interactive.png", sourceIdentity, documentId, contextEpoch),
        "the request after a cache barrier should be committable");
    runtime.EndPreviewInteraction();
    Check(runtime.CurrentPreviewInteraction() == 0u &&
              !runtime.IsPreviewInteractionCurrent(secondInteraction),
        "the second gesture should end independently");
    const auto lifecycleInteraction = runtime.BeginPreviewInteraction();
    (void)runtime.BeginRestoreRequest(contextEpoch);
    runtime.CancelRestoreRequest();
    Check(!runtime.IsPreviewInteractionCurrent(lifecycleInteraction),
        "lifecycle CancelRestoreRequest should end the active interaction");
}

}  // namespace

int main() {
    TestLatestPreviewWorkerReplacesPendingMoveOnlyTask();
    TestLatestPreviewWorkerReplacesTwoHundredPendingTasks();
    TestLatestPreviewWorkerCancelClearsPending();
    TestLatestPreviewWorkerSetClosingAndResetClearPending();
    TestLatestPreviewWorkerSurvivesUnexpectedException();
    TestPreviewJoinRetainsOpenAdmissionAndRespectsClose();
    TestRunningPreviewYieldsToNewerRequestInSameGesture();
    TestPreviewInteractionEpochAndCacheBarrier();

    fasticc::EditWorkspaceRuntime runtime;

    // A file path is not sufficient provenance for promoting an existing edit
    // session. Missing or changed file identity must reject the same-path
    // hand-off while preserving the current document, pixels, and history.
    {
        auto identity = [](std::uint64_t fileIndex) {
            fasticc::FileIdentityRecord result{};
            result.valid = true;
            result.fileSize = 11u;
            result.hasStableFileId = true;
            result.volumeSerialNumber = 3u;
            result.fileIndex = fileIndex;
            return result;
        };
        fasticc::EditWorkspaceRuntime identityRuntime;
        auto firstPreview = std::make_shared<fasticc::DecodedImage>();
        firstPreview->width = firstPreview->height = 1u;
        firstPreview->srgbPixels.resize(4u, 1u);
        identityRuntime.BeginWorkspace(firstPreview, L"same.png", {});
        const auto firstDocument = identityRuntime.Document().Id();
        identityRuntime.Session().MutableState().color.exposureEv = 0.25f;
        const auto firstStateVersion = identityRuntime.Session().StateVersion();

        auto verifiedPreview = std::make_shared<fasticc::DecodedImage>();
        verifiedPreview->width = verifiedPreview->height = 1u;
        verifiedPreview->srgbPixels.resize(4u, 2u);
        identityRuntime.BeginWorkspace(verifiedPreview, L"same.png", identity(7u));
        Check(identityRuntime.OriginalPreview() == firstPreview &&
                  !identityRuntime.SourceIdentity().valid &&
                  identityRuntime.Document().Id() == firstDocument &&
                  identityRuntime.Session().StateVersion() == firstStateVersion,
              "same-path promotion must preserve the session when old identity is missing");

        auto missingAgain = std::make_shared<fasticc::DecodedImage>();
        missingAgain->width = missingAgain->height = 1u;
        missingAgain->srgbPixels.resize(4u, 3u);
        identityRuntime.EnsureRasterEditSession(missingAgain, L"same.png", {});
        Check(identityRuntime.OriginalPreview() == firstPreview &&
                  !identityRuntime.SourceIdentity().valid &&
                  identityRuntime.Document().Id() == firstDocument &&
                  identityRuntime.Session().StateVersion() == firstStateVersion,
              "same-path promotion must reject a missing identity without reset");

        // A verified source can be opened explicitly under a distinct path;
        // subsequent same-path calls with either missing or changed identity
        // must still preserve that workspace.
        identityRuntime.BeginWorkspace(verifiedPreview, L"verified.png", identity(7u));
        const auto verifiedDocument = identityRuntime.Document().Id();
        identityRuntime.Session().MutableState().color.exposureEv = 0.5f;
        const auto verifiedStateVersion = identityRuntime.Session().StateVersion();
        identityRuntime.EnsureRasterEditSession(nullptr, L"verified.png", identity(7u));
        Check(identityRuntime.Document().Id() == verifiedDocument &&
                  identityRuntime.Session().StateVersion() == verifiedStateVersion &&
                  identityRuntime.OriginalPreview() == verifiedPreview,
              "verified same-source hand-off must preserve edit history and pixels");

        identityRuntime.EnsureRasterEditSession(missingAgain, L"verified.png", {});
        Check(identityRuntime.OriginalPreview() == verifiedPreview &&
                  identityRuntime.SourceIdentity().valid &&
                  identityRuntime.Document().Id() == verifiedDocument &&
                  identityRuntime.Session().StateVersion() == verifiedStateVersion,
              "same-path promotion must reject a missing new identity");

        auto changedPreview = std::make_shared<fasticc::DecodedImage>();
        changedPreview->width = changedPreview->height = 1u;
        changedPreview->srgbPixels.resize(4u, 4u);
        identityRuntime.EnsureRasterEditSession(changedPreview, L"verified.png", identity(8u));
        Check(identityRuntime.OriginalPreview() == verifiedPreview &&
                  identityRuntime.SourceIdentity().fileIndex == 7u &&
                  identityRuntime.Document().Id() == verifiedDocument &&
                  identityRuntime.Session().StateVersion() == verifiedStateVersion,
              "same-path promotion must reject a changed file identity");
    }

    runtime.BeginWorkspace(nullptr, L"source.png", {});
    Check(runtime.Active(), "workspace should become active");
    Check(runtime.SourcePath() == L"source.png", "workspace should own source path");
    Check(!runtime.SaveBusy(), "new workspace should not be saving");

    const auto sourceEpoch = runtime.ContextEpoch();
    const auto restoreRequest = runtime.BeginRestoreRequest(sourceEpoch);
    Check(restoreRequest.sourceRevision == sourceEpoch,
          "Restore request must use the current original-preview context epoch");
    Check(runtime.RestoreRequestActive(),
          "begin Restore request should publish atomic active state");
    Check(runtime.IsRestoreRequestCurrent(restoreRequest),
          "workspace should own the active Restore request");
    Check(runtime.CanCommitRestore(restoreRequest, L"source.png"),
          "current Restore request should match its source");
    const auto sourceRevisionRequest = runtime.BeginRestoreRequest(sourceEpoch);
    Check(sourceRevisionRequest.sourceRevision == sourceEpoch,
          "Restore source identity must be the original-preview context epoch");
    Check(!runtime.CanCommitRestore(sourceRevisionRequest, L"other.png"),
          "Restore request must reject a different source path");
    Check(runtime.CanCommitRestore(sourceRevisionRequest, L"source.png"),
          "Restore request should commit against its original preview epoch");
    const auto staleSourceRequest = runtime.BeginRestoreRequest(sourceEpoch - 1u);
    Check(!runtime.CanCommitRestore(staleSourceRequest, L"source.png"),
          "Restore request should reject a stale original-preview epoch");
    const auto newerRestoreRequest = runtime.BeginRestoreRequest(sourceEpoch);
    Check(!runtime.IsRestoreRequestCurrent(restoreRequest),
          "new Restore request must invalidate the old request");
    Check(runtime.IsRestoreRequestCurrent(newerRestoreRequest),
          "new Restore request should become current");
    Check(runtime.CompleteRestoreRequest(newerRestoreRequest),
          "matching Restore completion should retire the active request");
    Check(!runtime.RestoreRequestActive() && !runtime.IsRestoreRequestCurrent(newerRestoreRequest),
          "completed Restore request must no longer be current");

    // An old completion must not cancel a newer request (the request-id and
    // generation pair is the exact retirement identity).
    const auto oldRestoreRequest = runtime.BeginRestoreRequest();
    const auto currentRestoreRequest = runtime.BeginRestoreRequest();
    Check(!runtime.CompleteRestoreRequest(oldRestoreRequest),
          "late completion of an old Restore request must be rejected");
    Check(runtime.RestoreRequestActive() &&
              runtime.IsRestoreRequestCurrent(currentRestoreRequest),
          "late old completion must preserve the newer Restore request");
    Check(runtime.CompleteRestoreRequest(currentRestoreRequest),
          "newer Restore request should complete exactly once");
    Check(!runtime.CompleteRestoreRequest(currentRestoreRequest),
          "a Restore request cannot be retired twice");

    const auto first = runtime.BeginPrepare(L"A");
    Check(runtime.PrepareBusy(), "begin prepare should own busy state");
    Check(runtime.PrepareGeneration() == first.generation, "prepare generation should be owned by runtime");
    Check(runtime.CanCommitPrepare(first), "first prepare should be current");

    const auto second = runtime.BeginPrepare(L"B");
    Check(!runtime.CanCommitPrepare(first), "new prepare must invalidate old prepare");
    Check(runtime.CanCommitPrepare(second), "second prepare should be current");
    Check(runtime.OwnsPrepareGeneration(second.generation), "runtime should own second generation");

    bool delivered = false;
    Check(runtime.DeliverPrepareIfCurrent(second, [&delivered]() {
        delivered = true;
        return true;
    }), "current prepare should deliver");
    Check(delivered, "current prepare callback should run");
    Check(runtime.CompletePrepareGeneration(second.generation), "matching generation should complete");
    Check(!runtime.PrepareBusy() && runtime.PrepareGeneration() == 0u,
        "complete prepare should clear bookkeeping");

    runtime.MarkSaveQueued();
    Check(runtime.SaveBusy(), "save busy state should be runtime-owned");
    runtime.MarkSaveFailed();
    Check(!runtime.SaveBusy(), "save failure should clear save busy state");

    Check(runtime.AdoptOriginalDiskPath(L"backup.png"), "first backup path should be adopted");
    Check(!runtime.AdoptOriginalDiskPath(L"other.png"), "existing backup path must not be replaced");

    fasticc::EditOperation operation{};
    runtime.AppendRecipeOperation(operation);
    Check(!runtime.Recipe().Empty(), "recipe append should be behavior-owned");
    runtime.TruncateRecipe(0u);
    Check(runtime.Recipe().Empty(), "recipe truncate should be behavior-owned");

    runtime.NextRecipePreviewGeneration();
    Check(runtime.CurrentRecipePreviewGeneration() == 1u, "preview generation should be runtime-owned");

    const std::wstring backup = runtime.ResetWorkspace();
    Check(backup == L"backup.png", "reset should hand backup path to UI for platform cleanup");
    Check(!runtime.Active() && runtime.SourcePath().empty(), "reset should clear workspace lifecycle state");

    const auto closing = runtime.BeginPrepare(L"C");
    const auto closingRestore = runtime.BeginRestoreRequest(sourceEpoch);
    runtime.SetClosing(true);
    Check(!runtime.CanCommitPrepare(closing), "closing must block prepare commit");
    Check(!runtime.IsRestoreRequestCurrent(closingRestore),
          "closing must invalidate Restore request commit");

    runtime.SetClosing(false);
    runtime.SetWindowAlive(false);
    const auto deadWindow = runtime.BeginPrepare(L"D");
    Check(!runtime.CanCommitPrepare(deadWindow), "dead window must block prepare commit");

    // UNIT D tests
    // 1. Preview LRU Cache & byte budget
    runtime.SetWindowAlive(true);

    auto originalPixels = std::make_shared<fasticc::DecodedImage>();
    originalPixels->width = 1u;
    originalPixels->height = 1u;
    originalPixels->srgbPixels = {10u, 20u, 30u, 255u};
    runtime.BeginWorkspace(originalPixels, L"doc.png", {});
    const auto originalEpoch = runtime.ContextEpoch();
    const auto originalPreviewGeneration = runtime.CurrentPreviewGeneration();
    const auto originalDocId = runtime.Document().Id();
    const auto originalStateVersion = runtime.Session().StateVersion();

    const auto restoreBeforeSourceReplacement = runtime.BeginRestoreRequest();
    const auto sourceReplacementCacheKey = runtime.MakePreviewKey(17u);
    runtime.StoreRenderedPreview(sourceReplacementCacheKey, originalPixels);
    auto& restoreState = runtime.Session().MutableState();
    restoreState.autoOptimize.intentValid = true;
    restoreState.autoOptimize.intent.enabled = true;
    restoreState.autoOptimize.planValid = true;
    restoreState.autoOptimize.plan.restoreEngineActive = true;
    restoreState.autoOptimize.restoreArtifact.artifactId = 17u;
    restoreState.autoOptimize.plan.restoreArtifact.artifactId = 18u;
    restoreState.autoOptimize.restoreDiagnostics.mode = "runtime-only";

    auto replacementPixels = std::make_shared<fasticc::DecodedImage>();
    replacementPixels->width = 1u;
    replacementPixels->height = 1u;
    replacementPixels->srgbPixels = {200u, 150u, 100u, 255u};
    runtime.SetOriginalPreview(replacementPixels);
    Check(runtime.OriginalPreview() == replacementPixels,
          "source replacement should publish the new preview pixels");
    Check(runtime.ContextEpoch() > originalEpoch,
          "source replacement must advance the context epoch");
    Check(runtime.CurrentPreviewGeneration() > originalPreviewGeneration,
          "source replacement must advance the preview generation");
    Check(runtime.RenderedPreviewCacheBytes() == 0u,
          "source replacement must clear rendered preview cache");
    Check(!runtime.RestoreRequestActive() &&
              !runtime.IsRestoreRequestCurrent(restoreBeforeSourceReplacement),
          "source replacement must cancel the old Restore request");
    const fasticc::DocumentSession& clearedSession = runtime.Session();
    const auto& clearedRestoreState = clearedSession.State();
    Check(!clearedRestoreState.autoOptimize.restoreArtifact.Valid() &&
              !clearedRestoreState.autoOptimize.plan.restoreArtifact.Valid() &&
              clearedRestoreState.autoOptimize.restoreDiagnostics.mode.empty(),
          "source replacement must clear runtime Restore metadata");
    Check(!runtime.IsPreviewCurrent(
              originalPreviewGeneration, originalEpoch, runtime.SourceIdentity(),
              originalDocId, originalStateVersion),
          "source replacement must expire the old preview identity");

    runtime.SetRenderedPreviewCacheBudget(1000); // 1000 bytes budget

    auto img1 = std::make_shared<fasticc::DecodedImage>();
    img1->srgbPixels.resize(400); // 400 bytes

    auto img2 = std::make_shared<fasticc::DecodedImage>();
    img2->srgbPixels.resize(400); // 400 bytes

    auto img3 = std::make_shared<fasticc::DecodedImage>();
    img3->srgbPixels.resize(400); // 400 bytes

    auto key1 = runtime.MakePreviewKey(0);
    runtime.StoreRenderedPreview(key1, img1);
    Check(runtime.RenderedPreviewCacheBytes() == 400, "cache bytes should be 400");
    Check(runtime.LookupRenderedPreview(key1) == img1, "should lookup img1");

    auto key2 = runtime.MakePreviewKey(1);
    runtime.StoreRenderedPreview(key2, img2);
    Check(runtime.RenderedPreviewCacheBytes() == 800, "cache bytes should be 800");

    // Access key1 so key2 becomes LRU candidate
    Check(runtime.LookupRenderedPreview(key1) == img1, "should lookup img1 again");

    // Storing key3 (400 bytes) will exceed 1000 budget (800+400 = 1200 > 1000) -> key2 should be evicted!
    auto key3 = runtime.MakePreviewKey(2);
    runtime.StoreRenderedPreview(key3, img3);
    Check(runtime.RenderedPreviewCacheBytes() <= 1000, "cache bytes should not exceed budget");
    Check(runtime.LookupRenderedPreview(key1) != nullptr, "key1 should still be present");
    Check(runtime.LookupRenderedPreview(key2) == nullptr, "key2 should have been evicted by LRU");
    Check(runtime.LookupRenderedPreview(key3) != nullptr, "key3 should be present");

    // Display preparation may expand a payload after insertion. Recalculate
    // from the shared image before applying a memory budget.
    runtime.ClearRenderedPreviewCache();
    runtime.SetRenderedPreviewCacheBudget(12u);
    auto expanded = std::make_shared<fasticc::DecodedImage>();
    expanded->srgbPixels.resize(8u);
    const auto expandedKey = runtime.MakePreviewKey(3u);
    runtime.StoreRenderedPreview(expandedKey, expanded);
    expanded->displayPixels.resize(8u);
    runtime.RecalculateRenderedPreviewCacheBytes();
    Check(runtime.RenderedPreviewCacheBytes() == 16u,
          "cache accounting must include display buffer expansion");
    runtime.TrimRenderedPreviewCache(12u);
    Check(runtime.LookupRenderedPreview(expandedKey) == nullptr,
          "trim must use recalculated display-buffer bytes");

    // 2. Async authority & IsPreviewCurrent
    const auto currentGen = runtime.NextPreviewGeneration();
    const auto currentEpoch = runtime.ContextEpoch();
    const auto currentIdentity = runtime.SourceIdentity();
    const auto currentDocId = runtime.Document().Id();
    const auto currentStateVer = runtime.Session().StateVersion();

    Check(runtime.IsPreviewCurrent(currentGen, currentEpoch, currentIdentity, currentDocId, currentStateVer),
          "exact match should be current");
    Check(!runtime.IsPreviewCurrent(currentGen - 1, currentEpoch, currentIdentity, currentDocId, currentStateVer),
          "stale generation should not be current");
    Check(!runtime.IsPreviewCurrent(currentGen, currentEpoch - 1, currentIdentity, currentDocId, currentStateVer),
          "stale context epoch should not be current");
    Check(!runtime.IsPreviewCurrent(currentGen, currentEpoch, currentIdentity, fasticc::DocumentId{currentDocId.value + 1u}, currentStateVer),
          "mismatched docId should not be current");
    Check(!runtime.IsPreviewCurrent(currentGen, currentEpoch, currentIdentity, currentDocId, currentStateVer + 1),
          "mismatched stateVersion should not be current");

    runtime.Session().MutableState().color.exposureEv = 0.25f;
    Check(!runtime.IsPreviewCurrent(currentGen, currentEpoch, currentIdentity, currentDocId, currentStateVer),
          "session state mutation must expire the old preview identity");
    runtime.NextPreviewGeneration();
    Check(!runtime.IsPreviewCurrent(currentGen, currentEpoch, currentIdentity, currentDocId,
                                    runtime.Session().StateVersion()),
          "new preview generation must expire the old preview identity");
    runtime.BeginWorkspace(replacementPixels, L"doc-next.png", {});
    Check(runtime.Document().Id().value != 0u && runtime.Document().Id() != currentDocId,
          "new source must create a new document identity");
    Check(!runtime.IsPreviewCurrent(currentGen, currentEpoch, currentIdentity, currentDocId,
                                    runtime.Session().StateVersion()),
          "new document identity must expire the old preview identity");

    // 2b. Dual-variant color toggle preview cache
    {
        const auto sameBaseState = +[](const fasticc::EditSessionState& a,
                                        const fasticc::EditSessionState& b) noexcept {
            return a.convertToCmyk == b.convertToCmyk &&
                a.convertToRgb == b.convertToRgb &&
                a.color.exposureEv == b.color.exposureEv;
        };
        fasticc::EditWorkspaceRuntime colorRuntime;
        colorRuntime.BeginWorkspace(replacementPixels, L"doc-color-toggle.png", {});

        fasticc::EditSessionRenderOptions colorOpts{};
        auto rgbVariant = std::make_shared<fasticc::DecodedImage>();
        rgbVariant->srgbPixels.resize(32u);
        auto cmykVariant = std::make_shared<fasticc::DecodedImage>();
        cmykVariant->srgbPixels.resize(32u);

        auto toggleState = colorRuntime.Session().State();
        toggleState.convertToCmyk = false;
        toggleState.convertToRgb = false;
        colorRuntime.StoreColorTogglePreview(toggleState, colorOpts, false, rgbVariant, sameBaseState);
        toggleState.convertToCmyk = true;
        colorRuntime.StoreColorTogglePreview(toggleState, colorOpts, true, cmykVariant, sameBaseState);

        Check(colorRuntime.LookupColorTogglePreview(toggleState, colorOpts, false, sameBaseState) == rgbVariant,
              "color toggle cache must retain RGB variant across CMYK toggle");
        Check(colorRuntime.LookupColorTogglePreview(toggleState, colorOpts, true, sameBaseState) == cmykVariant,
              "color toggle cache must retain CMYK variant");

        auto modifiedState = toggleState;
        modifiedState.color.exposureEv = 0.5f;
        Check(colorRuntime.LookupColorTogglePreview(modifiedState, colorOpts, false, sameBaseState) == nullptr,
              "non-color-mode edits must invalidate color toggle preview cache");

        colorRuntime.TrimRenderedPreviewCache(0u);
        Check(colorRuntime.LookupColorTogglePreview(toggleState, colorOpts, false, sameBaseState) == nullptr,
              "zero-budget trim must clear color toggle preview cache");

        colorRuntime.StoreColorTogglePreview(toggleState, colorOpts, false, rgbVariant, sameBaseState);
        colorRuntime.StoreColorTogglePreview(toggleState, colorOpts, true, cmykVariant, sameBaseState);
        colorRuntime.ResetWorkspace();
        Check(colorRuntime.LookupColorTogglePreview(toggleState, colorOpts, false, sameBaseState) == nullptr,
              "reset workspace must clear RGB color toggle preview cache");
        Check(colorRuntime.LookupColorTogglePreview(toggleState, colorOpts, true, sameBaseState) == nullptr,
              "reset workspace must clear CMYK color toggle preview cache");
    }

    // 3. GPU key formatting and parsing
    std::wstring gpuKey = runtime.MakeGpuPreviewKey(fasticc::EditSessionRenderOptions{});
    Check(fasticc::EditWorkspaceRuntime::IsGpuPreviewKey(gpuKey), "MakeGpuPreviewKey output should be recognized by IsGpuPreviewKey");
    Check(gpuKey.rfind(L"edit-preview://", 0) == 0, "GPU preview key must use edit-preview:// namespace");
    Check(!fasticc::EditWorkspaceRuntime::IsGpuPreviewKey(L"file:///test.png"), "normal URI should not be GPU preview key");

    // 4. Reset clears cache and advances context epoch
    const auto epochBefore = runtime.ContextEpoch();
    runtime.ResetWorkspace();
    Check(runtime.RenderedPreviewCacheBytes() == 0, "reset workspace must clear preview cache");
    Check(runtime.ContextEpoch() > epochBefore, "reset workspace must advance context epoch");

    std::cout << "PASS: edit workspace behavior runtime\n";
    return 0;
}

