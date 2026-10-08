#include "recipe_save_runtime.h"
#include "file_commit_transaction.h"

#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <thread>
#include <windows.h>

namespace {
void Check(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

bool SamePath(const std::wstring& left, const std::wstring& right) {
    return left == right;
}

std::unique_ptr<fasticc::RecipeSaveAsyncResult> MakeResult(
    const std::wstring& source,
    std::uint64_t revision,
    const fasticc::RecipeSaveSubmissionAuthority& authority) {
    auto result = std::make_unique<fasticc::RecipeSaveAsyncResult>();
    result->sourcePath = source;
    result->recipeRevision = revision;
    result->generation = authority.generation;
    result->latestGenerationToken = authority.token;
    return result;
}

void WriteBytes(const std::filesystem::path& path, const std::string& value) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    Check(stream.good(), "boundary fixture must open for writing");
    stream.write(value.data(), static_cast<std::streamsize>(value.size()));
    stream.close();
    Check(stream.good(), "boundary fixture must finish writing");
}

std::string ReadBytes(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    Check(stream.good(), "published boundary fixture must open for reading");
    return std::string(
        std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

std::filesystem::path MakeBoundaryRoot() {
    const std::filesystem::path root = std::filesystem::current_path() /
        L"out" / L"temp" /
        (L"recipe_save_commit_boundary_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code error;
    std::filesystem::remove_all(root, error);
    error.clear();
    std::filesystem::create_directories(root, error);
    Check(!error, "boundary fixture directory must be created under the build output");
    return root;
}

void CheckCommitCancellationWins() {
    fasticc::RecipeSaveRuntime runtime;
    const auto authority = runtime.BeginSubmission(L"cancel-before-commit.jpg", 41u);
    runtime.EnqueueLatest(MakeResult(
        L"cancel-before-commit.jpg", 41u, authority), SamePath);
    auto running = runtime.WaitTakeNext();
    Check(running && running->generation == authority.generation,
          "cancel boundary test must take the exact request");

    std::mutex gateMutex;
    std::condition_variable gate;
    bool cancellationStarted = false;
    bool cancellationDone = false;
    std::thread canceller([&]() {
        {
            std::lock_guard<std::mutex> lock(gateMutex);
            cancellationStarted = true;
        }
        gate.notify_one();
        const auto result = runtime.RequestCancellation(
            L"cancel-before-commit.jpg", authority.generation, 41u);
        Check(result == fasticc::RecipeSaveCancellationDecision::Cancelled,
              "cancellation must win before the commit transition");
        {
            std::lock_guard<std::mutex> lock(gateMutex);
            cancellationDone = true;
        }
        gate.notify_one();
    });
    {
        std::unique_lock<std::mutex> lock(gateMutex);
        gate.wait(lock, [&]() { return cancellationStarted; });
        gate.wait(lock, [&]() { return cancellationDone; });
    }
    canceller.join();

    Check(runtime.TryBeginCommit(
               L"cancel-before-commit.jpg", authority.generation, 41u) ==
              fasticc::RecipeSaveCommitDecision::Cancelled,
          "a cancellation that wins the boundary must prevent submission");
    const auto completion = runtime.AccountTerminalRecord(
        fasticc::RecipeSaveTerminalRecord{
            L"cancel-before-commit.jpg", authority.generation, 41u,
            fasticc::RecipeSaveTerminalKind::Cancelled});
    Check(completion.accounted && completion.remaining == 0u,
          "cancelled request must have one terminal accounting step");
}

void CheckCommitWinsCancellationCompletes() {
    fasticc::RecipeSaveRuntime runtime;
    const auto authority = runtime.BeginSubmission(L"commit-wins.jpg", 42u);
    runtime.EnqueueLatest(MakeResult(L"commit-wins.jpg", 42u, authority), SamePath);
    auto running = runtime.WaitTakeNext();
    Check(running && running->generation == authority.generation,
          "commit boundary test must take the exact request");
    fasticc::EditCommitPostAction action;
    action.kind = fasticc::EditCommitPostActionKind::OpenExternalEditor;
    Check(runtime.AttachPostActionToLatest(L"commit-wins.jpg", 42u, action, 4201u),
          "delivered commit test action must attach");
    Check(runtime.MarkReadyToCommit(
              L"commit-wins.jpg", authority.generation, 42u),
          "rendered request must enter ready-to-commit state");
    Check(runtime.TryBeginCommit(
               L"commit-wins.jpg", authority.generation, 42u) ==
              fasticc::RecipeSaveCommitDecision::Started,
          "commit must acquire the boundary before cancellation");
    Check(runtime.RequestCancellation(
              L"commit-wins.jpg", authority.generation, 42u) ==
              fasticc::RecipeSaveCancellationDecision::CommitInProgress,
          "cancellation after commit start must report commit ownership");
    Check(runtime.CompleteCommit(
              L"commit-wins.jpg", authority.generation, 42u, true),
          "commit owner must be able to publish completion after cancellation");
    const auto completion = runtime.AccountCompletion(
        L"commit-wins.jpg", authority.generation, 42u);
    Check(completion.accounted && completion.latestForSource &&
              completion.remaining == 0u,
          "commit-winner completion must retire its exact source bookkeeping");
    Check(runtime.PendingPostActionAuthority(L"commit-wins.jpg").value_or(0u) == 4201u,
          "delivered accounting must leave post action for the UI handler to take");
    Check(runtime.TakePostAction(
              L"commit-wins.jpg", authority.generation, 42u).has_value(),
          "UI handler must still be able to consume delivered post action");
    Check(!runtime.HasQueuedSource(L"commit-wins.jpg"),
          "commit-winner completion must clear queued source state");
}

void CheckUndeliveredResultPayload() {
    fasticc::RecipeSaveRuntime runtime;
    const auto authority = runtime.BeginSubmission(L"undelivered.jpg", 43u);
    runtime.EnqueueLatest(MakeResult(L"undelivered.jpg", 43u, authority), SamePath);
    auto running = runtime.WaitTakeNext();
    Check(running && running->generation == authority.generation,
          "undelivered test must retain the worker payload");
    running->backupPath = L"undelivered.jpg.qiewer-backup";
    fasticc::RecipeSaveAsyncResult* originalPayload = running.get();
    fasticc::EditCommitPostAction action;
    action.kind = fasticc::EditCommitPostActionKind::OpenExternalEditor;
    Check(runtime.AttachPostActionToLatest(L"undelivered.jpg", 43u, action, 4301u),
          "undelivered test action must attach");

    std::thread failedPost([&]() {
        Check(runtime.RecordUndeliveredResult(std::move(running)),
              "worker must publish the exact undelivered result payload");
    });
    failedPost.join();
    Check(runtime.PendingCount() == 1u && runtime.HasQueuedSource(L"undelivered.jpg") &&
              runtime.PendingPostActionAuthority(L"undelivered.jpg").value_or(0u) == 4301u,
          "result publication must not mutate UI maps before UI consumption");

    auto results = runtime.TakeUndeliveredResults();
    Check(results.size() == 1u && results.front().get() == originalPayload &&
              results.front()->backupPath == L"undelivered.jpg.qiewer-backup",
          "UI must receive the original undelivered payload with backup diagnostics");
    const auto completion = runtime.AccountCompletion(
        results.front()->sourcePath, results.front()->generation,
        results.front()->recipeRevision, fasticc::RecipeSaveTerminalKind::Undelivered);
    Check(completion.accounted && completion.remaining == 0u,
          "UI terminal consumption must decrement pending exactly once");
    Check(completion.retiredPostActionAuthority == 4301u,
          "terminal accounting must return the exact UI post-action authority");
    Check(!runtime.HasQueuedSource(L"undelivered.jpg") &&
              !runtime.PendingPostActionAuthority(L"undelivered.jpg"),
          "UI terminal consumption must clear source and post-action maps");
    const auto duplicate = runtime.AccountCompletion(
        results.front()->sourcePath, results.front()->generation,
        results.front()->recipeRevision, fasticc::RecipeSaveTerminalKind::Undelivered);
    Check(!duplicate.accounted && runtime.PendingCount() == 0u,
          "duplicate terminal consumption must not decrement again");
}

void CheckRealCommitBoundaryWithTransaction() {
    const std::filesystem::path root = MakeBoundaryRoot();
    const std::filesystem::path source = root / L"source.bin";
    const std::filesystem::path cancelledStage = root / L"cancelled-stage.bin";
    const std::filesystem::path cancelledDestination = root / L"cancelled.bin";
    WriteBytes(source, "source");
    WriteBytes(cancelledStage, "must-not-publish");

    // The barrier is placed between the render/verify handoff and
    // TryBeginCommit.  Cancellation wins this owner transition, so the real
    // FileCommitTransaction is never entered and its staging file remains
    // available for the caller's cancellation cleanup.
    fasticc::RecipeSaveRuntime cancelRuntime;
    const auto cancelledAuthority = cancelRuntime.BeginSubmission(source.wstring(), 51u);
    cancelRuntime.EnqueueLatest(MakeResult(
        source.wstring(), 51u, cancelledAuthority), SamePath);
    auto cancelledResult = cancelRuntime.WaitTakeNext();
    Check(cancelledResult != nullptr, "cancel barrier must take its request");
    Check(cancelRuntime.MarkReadyToCommit(
              source.wstring(), cancelledAuthority.generation, 51u),
          "cancel barrier must mark the request ready");

    std::mutex cancelMutex;
    std::condition_variable cancelCondition;
    bool cancelAttemptReady = false;
    bool releaseCancelAttempt = false;
    std::atomic<fasticc::RecipeSaveCommitDecision> cancelDecision{
        fasticc::RecipeSaveCommitDecision::Stale};
    std::thread cancelAttempt([&]() {
        {
            std::lock_guard<std::mutex> lock(cancelMutex);
            cancelAttemptReady = true;
        }
        cancelCondition.notify_one();
        {
            std::unique_lock<std::mutex> lock(cancelMutex);
            cancelCondition.wait(lock, [&]() { return releaseCancelAttempt; });
        }
        cancelDecision.store(cancelRuntime.TryBeginCommit(
            source.wstring(), cancelledAuthority.generation, 51u));
    });
    {
        std::unique_lock<std::mutex> lock(cancelMutex);
        cancelCondition.wait(lock, [&]() { return cancelAttemptReady; });
    }
    Check(cancelRuntime.RequestCancellation(
              source.wstring(), cancelledAuthority.generation, 51u) ==
              fasticc::RecipeSaveCancellationDecision::Cancelled,
          "cancel barrier must win before TryBeginCommit");
    {
        std::lock_guard<std::mutex> lock(cancelMutex);
        releaseCancelAttempt = true;
    }
    cancelCondition.notify_one();
    cancelAttempt.join();
    Check(cancelDecision.load() == fasticc::RecipeSaveCommitDecision::Cancelled,
          "cancelled request must never acquire commit ownership");
    Check(!std::filesystem::exists(cancelledDestination) &&
              std::filesystem::exists(cancelledStage),
          "cancel-before-commit must not publish through FileCommitTransaction");
    const auto cancelledAccounting = cancelRuntime.AccountCompletion(
        source.wstring(), cancelledAuthority.generation, 51u,
        fasticc::RecipeSaveTerminalKind::Cancelled);
    Check(cancelledAccounting.accounted && cancelledAccounting.remaining == 0u,
          "cancel-before-commit must have one terminal accounting step");

    // The second barrier lets TryBeginCommit win first.  A cancellation and a
    // newer same-source generation then arrive while the real transaction is
    // paused, so the published result must still be completed/accounted.
    const std::filesystem::path committedStage = root / L"committed-stage.bin";
    const std::filesystem::path committedDestination = root / L"committed.bin";
    WriteBytes(committedStage, "published-by-commit-winner");

    fasticc::RecipeSaveRuntime commitRuntime;
    const auto committedAuthority = commitRuntime.BeginSubmission(source.wstring(), 61u);
    commitRuntime.EnqueueLatest(MakeResult(
        source.wstring(), 61u, committedAuthority), SamePath);
    auto committedResult = commitRuntime.WaitTakeNext();
    Check(committedResult != nullptr, "commit barrier must take its request");
    Check(commitRuntime.MarkReadyToCommit(
              source.wstring(), committedAuthority.generation, 61u),
          "commit barrier must mark the request ready");

    std::mutex commitMutex;
    std::condition_variable commitCondition;
    bool beginAttemptReady = false;
    bool releaseBeginAttempt = false;
    bool commitStarted = false;
    bool releasePublish = false;
    std::atomic<fasticc::RecipeSaveCommitDecision> commitDecision{
        fasticc::RecipeSaveCommitDecision::Stale};
    std::atomic<bool> published{false};
    std::thread commitAttempt([&]() {
        {
            std::lock_guard<std::mutex> lock(commitMutex);
            beginAttemptReady = true;
        }
        commitCondition.notify_one();
        {
            std::unique_lock<std::mutex> lock(commitMutex);
            commitCondition.wait(lock, [&]() { return releaseBeginAttempt; });
        }
        const auto decision = commitRuntime.TryBeginCommit(
            source.wstring(), committedAuthority.generation, 61u);
        commitDecision.store(decision);
        if (decision != fasticc::RecipeSaveCommitDecision::Started) return;
        {
            std::lock_guard<std::mutex> lock(commitMutex);
            commitStarted = true;
        }
        commitCondition.notify_one();
        {
            std::unique_lock<std::mutex> lock(commitMutex);
            commitCondition.wait(lock, [&]() { return releasePublish; });
        }
        const auto publication = fasticc::FileCommitTransaction::PublishNew(
            committedStage.wstring(), committedDestination.wstring());
        published.store(publication.committed);
        Check(commitRuntime.CompleteCommit(
                  source.wstring(), committedAuthority.generation, 61u,
                  publication.committed),
              "commit winner must complete after the real transaction returns");
    });
    {
        std::unique_lock<std::mutex> lock(commitMutex);
        commitCondition.wait(lock, [&]() { return beginAttemptReady; });
        releaseBeginAttempt = true;
    }
    commitCondition.notify_one();
    {
        std::unique_lock<std::mutex> lock(commitMutex);
        commitCondition.wait(lock, [&]() { return commitStarted; });
    }
    Check(commitDecision.load() == fasticc::RecipeSaveCommitDecision::Started,
          "commit winner must acquire the boundary before cancellation");
    Check(commitRuntime.RequestCancellation(
              source.wstring(), committedAuthority.generation, 61u) ==
              fasticc::RecipeSaveCancellationDecision::CommitInProgress,
          "cancellation after TryBeginCommit must retain commit responsibility");
    const auto supersedingAuthority = commitRuntime.BeginSubmission(source.wstring(), 62u);
    commitRuntime.EnqueueLatest(MakeResult(
        source.wstring(), 62u, supersedingAuthority), SamePath);
    {
        std::lock_guard<std::mutex> lock(commitMutex);
        releasePublish = true;
    }
    commitCondition.notify_one();
    commitAttempt.join();
    Check(published.load() && std::filesystem::exists(committedDestination) &&
              ReadBytes(committedDestination) == "published-by-commit-winner",
          "commit winner must publish the real transaction result");
    const auto committedAccounting = commitRuntime.AccountCompletion(
        source.wstring(), committedAuthority.generation, 61u);
    Check(committedAccounting.accounted && !committedAccounting.latestForSource &&
              committedAccounting.remaining == 1u,
          "superseded committed result must still be accounted exactly once");
    const std::size_t dropped = commitRuntime.CancelGenerationsAndDropQueued();
    Check(dropped == 1u && commitRuntime.PendingCount() == 0u,
          "superseding queued request must retire without touching the committed result");

    std::error_code error;
    std::filesystem::remove_all(root, error);
    Check(!error, "boundary fixture cleanup must finish");
}
}

int main() {
    fasticc::RecipeSaveRuntime runtime;

    CheckCommitCancellationWins();
    CheckCommitWinsCancellationCompletes();
    CheckUndeliveredResultPayload();
    CheckRealCommitBoundaryWithTransaction();

    const auto firstAuthority = runtime.BeginSubmission(L"a.jpg", 1u);
    Check(firstAuthority.generation > 0u && firstAuthority.token,
          "submission must receive a generation token");
    Check(runtime.IsRevisionQueued(L"a.jpg", 1u), "queued revision must be tracked");
    runtime.EnqueueLatest(MakeResult(L"a.jpg", 1u, firstAuthority), SamePath);
    Check(runtime.PendingCount() == 1u, "first queued save must increment pending count");

    fasticc::EditCommitPostAction openAfterSave;
    openAfterSave.kind = fasticc::EditCommitPostActionKind::OpenExternalEditor;
    openAfterSave.path = L"a.jpg";
    Check(runtime.AttachPostActionToLatest(L"a.jpg", 1u, openAfterSave, 77u),
          "post action must attach to an already queued exact revision");
    Check(!runtime.TakePostAction(L"a.jpg", firstAuthority.generation + 1u, 1u).has_value(),
          "wrong generation must not consume the queued post action");
    auto attachedAction = runtime.TakePostAction(L"a.jpg", firstAuthority.generation, 1u);
    Check(attachedAction.has_value() && attachedAction->authority == 77u &&
          attachedAction->action.kind == fasticc::EditCommitPostActionKind::OpenExternalEditor,
          "exact generation/revision must receive the structured post action");
    Check(!runtime.TakePostAction(L"a.jpg", firstAuthority.generation, 1u).has_value(),
          "post action must be single-consume");

    // Simulate the worker starting revision 1, then UI scheduling a newer revision.
    auto runningFirst = runtime.WaitTakeNext();
    Check(runningFirst && runningFirst->generation == firstAuthority.generation,
          "worker must receive the queued generation");
    const auto secondAuthority = runtime.BeginSubmission(L"a.jpg", 2u);
    runtime.EnqueueLatest(MakeResult(L"a.jpg", 2u, secondAuthority), SamePath);
    Check(runtime.PendingCount() == 2u, "running + queued latest save must both be counted");
    Check(firstAuthority.token->load(std::memory_order_acquire) == secondAuthority.generation,
          "new same-source submission must invalidate the running generation token");

    const auto staleCompletion = runtime.AccountCompletion(
        runningFirst->sourcePath, runningFirst->generation, runningFirst->recipeRevision);
    Check(!staleCompletion.latestForSource && staleCompletion.remaining == 1u,
          "obsolete running save must complete as stale without clearing latest bookkeeping");

    auto runningSecond = runtime.WaitTakeNext();
    Check(runningSecond && runningSecond->generation == secondAuthority.generation,
          "worker must receive the latest queued revision");
    const auto latestCompletion = runtime.AccountCompletion(
        runningSecond->sourcePath, runningSecond->generation, runningSecond->recipeRevision);
    Check(latestCompletion.latestForSource && latestCompletion.remaining == 0u,
          "latest save completion must retire its source bookkeeping");
    Check(!runtime.HasQueuedSource(L"a.jpg"), "latest completion must clear queued revision");

    {
        fasticc::RecipeSaveRuntime supersedeRuntime;
        const auto first = supersedeRuntime.BeginSubmission(L"supersede.jpg", 1u);
        supersedeRuntime.EnqueueLatest(MakeResult(L"supersede.jpg", 1u, first), SamePath);
        fasticc::EditCommitPostAction action;
        action.kind = fasticc::EditCommitPostActionKind::DeleteSource;
        Check(supersedeRuntime.AttachPostActionToLatest(
                  L"supersede.jpg", 1u, action, 901u),
              "same-source post action must attach before supersede");
        const auto pendingAuthority =
            supersedeRuntime.PendingPostActionAuthority(L"supersede.jpg");
        Check(pendingAuthority && *pendingAuthority == 901u,
              "runtime must expose exact same-source post-action authority");
        supersedeRuntime.BeginSubmission(L"supersede.jpg", 2u);
        Check(!supersedeRuntime.PendingPostActionAuthority(L"supersede.jpg"),
              "new same-source submission must erase old post-action registration");
    }

    fasticc::FailedRecipeSaveSnapshot failure;
    failure.sourcePath = L"failed.jpg";
    runtime.StoreFailedSave(failure);
    Check(runtime.HasFailedSaves() && runtime.FailedSaveCount() == 1u,
          "failed save snapshot must be runtime-owned");
    Check(runtime.FailedSaveSnapshots().size() == 1u,
          "failed save snapshots must be readable without exposing the map");
    runtime.EraseFailedSave(L"failed.jpg");
    Check(!runtime.HasFailedSaves(), "failed save erase must update runtime state");

    const auto queuedA = runtime.BeginSubmission(L"b.jpg", 10u);
    const auto queuedB = runtime.BeginSubmission(L"c.jpg", 11u);
    runtime.EnqueueLatest(MakeResult(L"b.jpg", 10u, queuedA), SamePath);
    runtime.EnqueueLatest(MakeResult(L"c.jpg", 11u, queuedB), SamePath);
    fasticc::EditCommitPostAction deleteAfterSave;
    deleteAfterSave.kind = fasticc::EditCommitPostActionKind::DeleteSource;
    Check(runtime.AttachPostActionToLatest(L"b.jpg", 10u, deleteAfterSave, 88u),
          "shutdown test post action must attach");
    Check(runtime.PendingCount() == 2u, "two queued sources must be counted");
    const std::size_t dropped = runtime.CancelGenerationsAndDropQueued();
    Check(dropped == 2u && runtime.PendingCount() == 0u,
          "dropping queued shutdown work must remove it from pending accounting");
    Check(queuedA.token->load(std::memory_order_acquire) != queuedA.generation &&
          queuedB.token->load(std::memory_order_acquire) != queuedB.generation,
          "shutdown cancellation must invalidate every source generation token");

    Check(!runtime.TakePostAction(L"b.jpg", queuedA.generation, 10u).has_value(),
          "shutdown cancellation must clear structured post actions");

    runtime.ClearFailedSaves();
    std::cout << "PASS: recipe save runtime behavior\n";

    {
        fasticc::RecipeSaveRuntime drainRuntime;
        const auto submission = drainRuntime.BeginSubmission(L"drain.png", 12u);
        auto result = std::make_unique<fasticc::RecipeSaveAsyncResult>();
        result->sourcePath = L"drain.png";
        result->generation = submission.generation;
        result->recipeRevision = 12u;
        drainRuntime.EnqueueLatest(std::move(result), [](const std::wstring& a, const std::wstring& b) { return a == b; });
        fasticc::EditCommitPostAction close;
        close.kind = fasticc::EditCommitPostActionKind::CloseWindow;
        Check(drainRuntime.ArmDrainPostAction(close, 77u), "arm drain post action must succeed");
        Check(drainRuntime.HasDrainPostAction(), "has drain post action must be true");
        const auto accounting = drainRuntime.AccountCompletion(L"drain.png", submission.generation, 12u);
        Check(accounting.remaining == 0u, "remaining must be zero");
        const auto drain = drainRuntime.TakeDrainPostActionIfDrained(accounting.remaining);
        Check(drain.has_value(), "drain post action must have value");
        Check(drain->authority == 77u, "drain authority must match");
        Check(drain->action.kind == fasticc::EditCommitPostActionKind::CloseWindow, "drain kind must match");
        Check(!drainRuntime.HasDrainPostAction(), "has drain post action must be false after take");
    }
    return 0;
}
