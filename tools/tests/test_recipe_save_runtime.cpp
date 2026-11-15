#include "recipe_save_runtime.h"
#include "file_commit_transaction.h"

#include <array>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <stdexcept>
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

class SubmissionReservationGuard final {
public:
    SubmissionReservationGuard(
        fasticc::RecipeSaveRuntime& runtime,
        std::wstring source,
        std::uint64_t generation,
        std::uint64_t revision)
        : runtime_(runtime), source_(std::move(source)), generation_(generation),
          revision_(revision) {}

    ~SubmissionReservationGuard() {
        if (active_) {
            runtime_.CancelSubmission(source_, generation_, revision_);
        }
    }

    void Release() noexcept { active_ = false; }

private:
    fasticc::RecipeSaveRuntime& runtime_;
    std::wstring source_;
    std::uint64_t generation_ = 0u;
    std::uint64_t revision_ = 0u;
    bool active_ = true;
};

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

void CheckUnqueuedReservationIsRetired() {
    fasticc::RecipeSaveRuntime runtime;
    const auto authority = runtime.BeginSubmission(L"unqueued-reservation.jpg", 44u);
    fasticc::EditCommitPostAction action;
    action.kind = fasticc::EditCommitPostActionKind::DeleteSource;
    Check(!runtime.AttachPostActionToLatest(
              L"unqueued-reservation.jpg", 44u, action, 4401u),
          "an unqueued reservation must not claim the current post action");
    Check(runtime.RequestSnapshot(authority.generation).has_value(),
          "the reservation must be visible before cancellation");

    Check(runtime.CancelGenerationsAndDropQueued() == 0u,
          "an unqueued reservation must not be reported as a dropped queue item");
    Check(!runtime.RequestSnapshot(authority.generation).has_value(),
          "shutdown cancellation must retire an unqueued reservation");
    Check(!runtime.HasQueuedSource(L"unqueued-reservation.jpg") &&
              !runtime.PendingPostActionAuthority(L"unqueued-reservation.jpg"),
          "retiring an unqueued reservation must clear only its source bookkeeping");
    Check(runtime.PendingCount() == 0u,
          "retiring an unqueued reservation must not affect pending count");

    fasticc::RecipeSaveRuntime rollbackRuntime;
    const auto rollback = rollbackRuntime.BeginSubmission(
        L"begin-rollback.jpg", 440u);
    Check(!rollbackRuntime.AttachPostActionToLatest(
              L"begin-rollback.jpg", 440u, action, 4402u),
          "a pre-enqueue reservation has no published post-action authority");
    Check(rollbackRuntime.CancelSubmission(
              L"begin-rollback.jpg", rollback.generation, 440u) ==
              fasticc::RecipeSaveCancellationDecision::Cancelled,
          "pre-enqueue failure must symmetrically cancel its reservation");
    Check(!rollbackRuntime.RequestSnapshot(rollback.generation).has_value() &&
              !rollbackRuntime.HasQueuedSource(L"begin-rollback.jpg") &&
              !rollbackRuntime.PendingPostActionAuthority(L"begin-rollback.jpg"),
          "pre-enqueue rollback must retire its exact source bookkeeping");
}

void CheckEnqueueFailureReservationRollback() {
    fasticc::RecipeSaveRuntime failureRuntime;
    const std::wstring source = L"enqueue-failure.jpg";
    const auto authority = failureRuntime.BeginSubmission(source, 441u);
    {
        SubmissionReservationGuard reservation(
            failureRuntime, source, authority.generation, 441u);
        Check(!failureRuntime.EnqueueLatest(
                  MakeResult(L"different-source.jpg", 441u, authority), SamePath),
              "a mismatched enqueue must fail without admitting the reservation");
    }
    Check(!failureRuntime.RequestSnapshot(authority.generation).has_value() &&
              !failureRuntime.HasQueuedSource(source) &&
              failureRuntime.PendingCount() == 0u,
          "the reservation guard must retire an enqueue failure without pending ownership");

    fasticc::RecipeSaveRuntime exceptionRuntime;
    const std::wstring exceptionSource = L"enqueue-exception.jpg";
    const auto exceptionAuthority = exceptionRuntime.BeginSubmission(exceptionSource, 442u);
    bool caught = false;
    try {
        SubmissionReservationGuard reservation(
            exceptionRuntime, exceptionSource, exceptionAuthority.generation, 442u);
        Check(!exceptionRuntime.EnqueueLatest(
                  MakeResult(L"different-exception-source.jpg", 442u, exceptionAuthority),
                  SamePath),
              "the exception sequence must begin with a failed enqueue");
        throw std::runtime_error("simulate caller failure after enqueue rejection");
    } catch (const std::runtime_error&) {
        caught = true;
    }
    Check(caught &&
              !exceptionRuntime.RequestSnapshot(exceptionAuthority.generation).has_value() &&
              !exceptionRuntime.HasQueuedSource(exceptionSource) &&
              exceptionRuntime.PendingCount() == 0u,
          "exception unwinding must retire the same unqueued reservation exactly once");

    fasticc::RecipeSaveRuntime successRuntime;
    const std::wstring successSource = L"enqueue-success.jpg";
    const auto successAuthority = successRuntime.BeginSubmission(successSource, 443u);
    {
        SubmissionReservationGuard reservation(
            successRuntime, successSource, successAuthority.generation, 443u);
        Check(successRuntime.EnqueueLatest(
                  MakeResult(successSource, 443u, successAuthority), SamePath),
              "a matching enqueue must admit the reservation");
        reservation.Release();
    }
    Check(successRuntime.PendingCount() == 1u &&
              successRuntime.RequestSnapshot(successAuthority.generation).has_value(),
          "a released reservation guard must not cancel an admitted request");
    Check(successRuntime.CancelGenerationsAndDropQueued() == 1u &&
              successRuntime.PendingCount() == 0u,
          "the admitted guard sequence must remain normally cancellable");
}

void CheckCommittingReservationSurvivesShutdownCancellation() {
    fasticc::RecipeSaveRuntime runtime;
    const auto authority = runtime.BeginSubmission(L"committing-reservation.jpg", 45u);
    runtime.EnqueueLatest(MakeResult(
        L"committing-reservation.jpg", 45u, authority), SamePath);
    auto running = runtime.WaitTakeNext();
    Check(running && running->generation == authority.generation,
          "committing reservation test must take the exact request");
    fasticc::EditCommitPostAction action;
    action.kind = fasticc::EditCommitPostActionKind::OpenExternalEditor;
    Check(runtime.AttachPostActionToLatest(
              L"committing-reservation.jpg", 45u, action, 4501u),
          "committing reservation must retain its post action");
    Check(runtime.MarkReadyToCommit(
              L"committing-reservation.jpg", authority.generation, 45u),
          "committing reservation must become ready");
    Check(runtime.TryBeginCommit(
              L"committing-reservation.jpg", authority.generation, 45u) ==
              fasticc::RecipeSaveCommitDecision::Started,
          "committing reservation must acquire commit ownership");

    const auto queued = runtime.BeginSubmission(L"queued-during-commit.jpg", 46u);
    runtime.EnqueueLatest(MakeResult(
        L"queued-during-commit.jpg", 46u, queued), SamePath);
    fasticc::EditCommitPostAction queuedAction;
    queuedAction.kind = fasticc::EditCommitPostActionKind::DeleteSource;
    Check(runtime.AttachPostActionToLatest(
              L"queued-during-commit.jpg", 46u, queuedAction, 4601u),
          "shutdown test must attach the queued request action");
    Check(runtime.CancelGenerationsAndDropQueued() == 1u,
          "shutdown cancellation must report only the queued request as dropped");
    const auto snapshot = runtime.RequestSnapshot(authority.generation);
    Check(snapshot.has_value() && snapshot->state ==
              fasticc::RecipeSaveRequestState::Committing,
          "shutdown cancellation must preserve a request that owns commit");
    Check(runtime.HasQueuedSource(L"committing-reservation.jpg") &&
              runtime.PendingPostActionAuthority(
                  L"committing-reservation.jpg").value_or(0u) == 4501u,
          "shutdown cancellation must preserve committing source bookkeeping");
    Check(!runtime.HasQueuedSource(L"queued-during-commit.jpg") &&
              !runtime.PendingPostActionAuthority(L"queued-during-commit.jpg"),
          "shutdown cancellation must clear only dropped generation bookkeeping");

    Check(runtime.CompleteCommit(
              L"committing-reservation.jpg", authority.generation, 45u, true),
          "the preserved commit must still be completable");
    const auto accounting = runtime.AccountCompletion(
        L"committing-reservation.jpg", authority.generation, 45u);
    Check(accounting.accounted && accounting.remaining == 0u,
          "the preserved commit must retain one terminal accounting step");
}

void CheckLogicalPathKeyControlsSourceAliasing() {
    const auto upperKey = fasticc::MakeLogicalPathKey(
        L"C:\\QiewerCase\\Photo.JPG", L"C:\\QiewerCase",
        fasticc::PathCasePolicy::Sensitive);
    const auto lowerKey = fasticc::MakeLogicalPathKey(
        L"C:\\QiewerCase\\photo.jpg", L"C:\\QiewerCase",
        fasticc::PathCasePolicy::Sensitive);
    Check(!upperKey.empty() && !lowerKey.empty() && upperKey != lowerKey,
          "case-sensitive logical keys must preserve distinct source spellings");

    fasticc::RecipeSaveRuntime runtime;
    const auto upper = runtime.BeginSubmission(
        L"C:\\QiewerCase\\Photo.JPG", 46u, upperKey);
    runtime.EnqueueLatest(MakeResult(
        L"C:\\QiewerCase\\Photo.JPG", 46u, upper), fasticc::SamePath);
    const auto lower = runtime.BeginSubmission(
        L"C:\\QiewerCase\\photo.jpg", 47u, lowerKey);
    runtime.EnqueueLatest(MakeResult(
        L"C:\\QiewerCase\\photo.jpg", 47u, lower), fasticc::SamePath);

    Check(runtime.PendingCount() == 2u,
          "logical path keys must prevent case-sensitive sources from aliasing");
    Check(runtime.IsRevisionQueued(
              L"C:\\QiewerCase\\photo.jpg", 47u, lowerKey),
          "the logical key must locate the exact case-sensitive queued revision");
    const auto upperCompletion = runtime.AccountCompletion(
        L"C:\\QiewerCase\\Photo.JPG", upper.generation, 46u);
    const auto lowerCompletion = runtime.AccountCompletion(
        L"C:\\QiewerCase\\photo.jpg", lower.generation, 47u);
    Check(upperCompletion.accounted && lowerCompletion.accounted &&
              lowerCompletion.remaining == 0u,
          "distinct logical source keys must each receive terminal accounting");

    const auto insensitiveKey = fasticc::MakeLogicalPathKey(
        L"C:\\QiewerCase\\Photo.JPG", L"C:\\QiewerCase",
        fasticc::PathCasePolicy::Insensitive);
    fasticc::RecipeSaveRuntime insensitiveRuntime;
    const auto insensitive = insensitiveRuntime.BeginSubmission(
        L"C:\\QiewerCase\\Photo.JPG", 48u, insensitiveKey);
    insensitiveRuntime.EnqueueLatest(MakeResult(
        L"C:\\QiewerCase\\photo.jpg", 48u, insensitive), fasticc::SamePath);
    Check(insensitiveRuntime.PendingCount() == 1u &&
              insensitiveRuntime.IsRevisionQueued(
                  L"C:\\QiewerCase\\photo.jpg", 48u, insensitiveKey),
          "case-insensitive logical policy must alias equivalent source spellings");
    const auto currentAuthority = insensitiveRuntime.CurrentSubmissionAuthority(
        L"C:\\QiewerCase\\photo.jpg", 48u, insensitiveKey);
    Check(currentAuthority.has_value() &&
              currentAuthority->generation == insensitive.generation &&
              currentAuthority->token == insensitive.token &&
              currentAuthority->sourceKey == insensitiveKey,
          "the current authority query must return the exact aliased submission");
    const auto insensitiveCompletion = insensitiveRuntime.AccountCompletion(
        L"C:\\QiewerCase\\photo.jpg", insensitive.generation, 48u);
    Check(insensitiveCompletion.accounted && insensitiveCompletion.remaining == 0u,
          "case-insensitive aliased completion must retain exact accounting");
    Check(!insensitiveRuntime.CurrentSubmissionAuthority(
               L"C:\\QiewerCase\\photo.jpg", 48u, insensitiveKey),
          "accounted submissions must no longer expose a current authority");

    fasticc::RecipeSaveRuntime failedRuntime;
    fasticc::FailedRecipeSaveSnapshot failedSnapshot;
    failedSnapshot.sourcePath = L"C:\\QiewerCase\\Photo.JPG";
    failedSnapshot.sourceFileIdentity.logicalPathKey = insensitiveKey;
    failedRuntime.StoreFailedSave(failedSnapshot);
    Check(failedRuntime.HasFailedSaves() && failedRuntime.FailedSaveCount() == 1u &&
              failedRuntime.FailedSaveSnapshots().front().sourcePath ==
                  L"C:\\QiewerCase\\Photo.JPG",
          "failed snapshots must retain display spelling while using the logical key");
    const auto retryAuthority = failedRuntime.BeginSubmission(
        L"C:\\QiewerCase\\photo.jpg", 49u, insensitiveKey);
    Check(failedRuntime.HasFailedSaves(),
          "reserving a retry submission before enqueue must keep the failed snapshot intact");
    Check(failedRuntime.CancelSubmission(
              L"C:\\QiewerCase\\photo.jpg", retryAuthority.generation, 49u) ==
              fasticc::RecipeSaveCancellationDecision::Cancelled,
          "the failed alias retry reservation must be cancellable before enqueue");
    Check(failedRuntime.HasFailedSaves(),
          "cancelling an unqueued submission must not drop the failed snapshot");

    // Atomic retry handoff tests (P1-1, P1-2, P1-3):
    // 1. Frozen saveSettings, sessionRevision, and full DocumentSessionSnapshot roundtrip.
    // 2. Failed enqueue (null payload / stale failureId) keeps failedSaves_ intact.
    // 3. Atomic retry retires ONLY matching old failureId, assigns fresh generation,
    //    and a fast failure storing a newer failureId cannot be erased by stale cleanup.
    {
        fasticc::DocumentSession::DocumentSessionSnapshot sessionSnapshot;
        sessionSnapshot.valid = true;
        sessionSnapshot.sourceWidth = 320u;
        sessionSnapshot.sourceHeight = 240u;
        fasticc::DocumentSession::HistorySnapshotEntry e0{
            fasticc::EditSessionState{}, L"原始状态", 0u, 1u};
        fasticc::DocumentSession::HistorySnapshotEntry e1 = e0;
        e1.state.crop.quarterTurns = 1;
        e1.state.crop.enabled = true;
        e1.label = L"rotate-1";
        e1.revision = 1u;
        e1.historyNodeId = 2u;
        fasticc::DocumentSession::HistorySnapshotEntry e2 = e1;
        e2.state.crop.quarterTurns = 2;
        e2.label = L"rotate-2";
        e2.revision = 2u;
        e2.historyNodeId = 3u;
        fasticc::DocumentSession::HistorySnapshotEntry e3 = e2;
        e3.state.color.exposureEv = 1.25f;
        e3.label = L"brightness";
        e3.revision = 3u;
        e3.historyNodeId = 4u;
        sessionSnapshot.undo = {e0, e1, e2, e3};
        sessionSnapshot.currentState = e3.state;
        sessionSnapshot.savedState = e0.state;
        sessionSnapshot.revision = 3u;
        sessionSnapshot.savedRevision = 0u;
        sessionSnapshot.currentHistoryNodeId = 4u;
        sessionSnapshot.nextHistoryNodeId = 5u;
        sessionSnapshot.stateVersion = 4u;
        Check(sessionSnapshot.IsValid(), "snapshot fixture must satisfy DocumentSessionSnapshot::IsValid");

        fasticc::FailedRecipeSaveSnapshot retrySnapshot;
        retrySnapshot.sourcePath = L"C:\\QiewerCase\\Photo.JPG";
        retrySnapshot.sourceFileIdentity.valid = true;
        retrySnapshot.sourceFileIdentity.hasStableFileId = true;
        retrySnapshot.sourceFileIdentity.volumeSerialNumber = 55u;
        retrySnapshot.sourceFileIdentity.fileIndex = 88u;
        retrySnapshot.sourceFileIdentity.logicalPathKey = insensitiveKey;
        retrySnapshot.editSessionSave = true;
        retrySnapshot.overwriteRequested = false;
        retrySnapshot.sessionRevision = sessionSnapshot.revision;
        retrySnapshot.saveSettings.quickJpegQuality = 73;
        retrySnapshot.saveSettings.cropJpegQuality = 81;
        retrySnapshot.saveSettings.overwriteOriginal = false;
        retrySnapshot.hasSaveSettings = true;
        retrySnapshot.editSessionState = sessionSnapshot.currentState;
        retrySnapshot.editSessionSnapshot = sessionSnapshot;
        failedRuntime.StoreFailedSave(retrySnapshot);

        const auto storedOpt = failedRuntime.FindFailedSave(L"C:\\QiewerCase\\photo.jpg", insensitiveKey);
        Check(storedOpt.has_value() && storedOpt->failureId != 0u,
              "stored retry snapshot must carry a valid failureId");
        const auto stored = *storedOpt;

        // Failed retry enqueue (null result) leaves failed snapshot intact.
        Check(!failedRuntime.EnqueueFailedSessionRetry(stored, nullptr, SamePath),
              "null retry payload must fail cleanly");
        Check(failedRuntime.FindFailedSave(L"C:\\QiewerCase\\photo.jpg", insensitiveKey).has_value(),
              "failed enqueue must preserve existing failed snapshot");

        // Stale retry with wrong failureId must fail without touching newer snapshot.
        auto staleStored = stored;
        staleStored.failureId = stored.failureId + 999u;
        Check(!failedRuntime.EnqueueFailedSessionRetry(
                  staleStored, std::make_unique<fasticc::RecipeSaveAsyncResult>(), SamePath),
              "stale failureId retry must be rejected");
        Check(failedRuntime.FindFailedSave(L"C:\\QiewerCase\\photo.jpg", insensitiveKey).has_value(),
              "stale retry rejection must preserve stored failure snapshot");

        // Successful retry handoff atomically retires failed snapshot and freezes S1 params.
        fasticc::RecipeSaveSubmissionAuthority handoffAuth;
        Check(failedRuntime.EnqueueFailedSessionRetry(
                  stored, std::make_unique<fasticc::RecipeSaveAsyncResult>(), SamePath, &handoffAuth),
              "EnqueueFailedSessionRetry must enqueue valid retry snapshot");
        Check(handoffAuth.generation != retryAuthority.generation,
              "retry handoff must allocate a new generation");
        Check(!failedRuntime.HasFailedSaves(),
              "successful atomic retry handoff must retire the previous failed snapshot");

        auto dequeued = failedRuntime.WaitTakeNext();
        Check(dequeued != nullptr, "queued retry payload must be dequeued");
        Check(dequeued->recipeRevision == sessionSnapshot.revision &&
                  dequeued->saveSettings.quickJpegQuality == 73 &&
                  dequeued->saveSettings.cropJpegQuality == 81 &&
                  !dequeued->saveSettings.overwriteOriginal &&
                  dequeued->editSessionSnapshot.IsValid() &&
                  dequeued->editSessionSnapshot.undo.size() == 4u &&
                  dequeued->sourceToken.MatchesSubmission(
                      handoffAuth.generation, sessionSnapshot.revision, L"C:\\QiewerCase\\Photo.JPG"),
              "retry payload must inherit frozen settings, session revision, and full history snapshot");

        // Fast worker failure stores new failure record; stale cleanup by old failureId cannot erase it.
        failedRuntime.StoreFailedSave(retrySnapshot);
        const auto newerStored = failedRuntime.FindFailedSave(L"C:\\QiewerCase\\photo.jpg", insensitiveKey);
        Check(newerStored.has_value() && newerStored->failureId != stored.failureId,
              "fast retry failure must obtain a distinct failureId");
        failedRuntime.EraseFailedSaveIfId(
            L"C:\\QiewerCase\\photo.jpg", insensitiveKey, stored.failureId);
        Check(failedRuntime.FindFailedSave(L"C:\\QiewerCase\\photo.jpg", insensitiveKey).has_value(),
              "stale failureId cleanup must never erase a newer failure snapshot");
        failedRuntime.ClearFailedSaves();
    }

    fasticc::FailedRecipeSaveSnapshot eraseSnapshot;
    eraseSnapshot.sourcePath = L"C:\\QiewerCase\\Photo.JPG";
    eraseSnapshot.sourceFileIdentity.logicalPathKey = insensitiveKey;
    failedRuntime.StoreFailedSave(eraseSnapshot);
    failedRuntime.EraseFailedSave(
        L"C:\\QiewerCase\\photo.jpg", insensitiveKey);
    Check(!failedRuntime.HasFailedSaves(),
          "explicit failed-save cleanup must accept the existing logical key");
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

void CheckOrdinaryAdmissionAtomicity() {
    using fasticc::RecipeSaveAdmissionFault;
    using fasticc::RecipeSaveCommitDecision;
    using fasticc::RecipeSaveCancellationDecision;
    using fasticc::RecipeSaveRequestState;
    using fasticc::RecipeSaveTerminalKind;

    // Each injected failure happens after progressively more fallible work.
    // None is allowed to cancel the previously admitted save or its action.
    const std::array<RecipeSaveAdmissionFault, 5> faults = {
        RecipeSaveAdmissionFault::BeforeQueueInsert,
        RecipeSaveAdmissionFault::AfterQueueInsert,
        RecipeSaveAdmissionFault::AfterRevisionReservation,
        RecipeSaveAdmissionFault::AfterLatestReservation,
        RecipeSaveAdmissionFault::AfterPostActionReservation
    };
    for (const auto fault : faults) {
        fasticc::RecipeSaveRuntime runtime;
        const std::wstring source = L"atomic-queued.jpg";
        const auto first = runtime.BeginSubmission(source, 1u);
        Check(runtime.EnqueueLatest(MakeResult(source, 1u, first), SamePath),
              "initial queued save admission must succeed");
        fasticc::EditCommitPostAction action;
        action.kind = fasticc::EditCommitPostActionKind::CloseWindow;
        Check(runtime.AttachPostActionToLatest(source, 1u, action, 7001u),
              "S1 post action must be registered before S2 is prepared");
        fasticc::FailedRecipeSaveSnapshot failed;
        failed.sourcePath = source;
        failed.sourceFileIdentity.logicalPathKey = first.sourceKey;
        runtime.StoreFailedSave(failed);
        const auto beforeFailure = runtime.FindFailedSave(source, first.sourceKey);
        Check(beforeFailure && beforeFailure->failureId != 0u,
              "failed snapshot fixture must have a unique owner ID");

        const auto second = runtime.BeginSubmission(source, 2u);
        Check(runtime.PendingCount() == 1u && runtime.IsRevisionQueued(source, 1u) &&
                  first.token->load(std::memory_order_acquire) == first.generation,
              "preparing S2 must not publish generation or queued revision");
        fasticc::RecipeSavePostActionRegistration newAction{
            second.generation, 2u, 7002u, action};
        bool injected = false;
        try {
            runtime.EnqueueLatest(MakeResult(source, 2u, second), SamePath,
                fault, &newAction);
        } catch (const std::bad_alloc&) {
            injected = true;
        }
        Check(injected && runtime.PendingCount() == 1u &&
                  first.token->load(std::memory_order_acquire) == first.generation &&
                  runtime.IsRevisionQueued(source, 1u),
              "failed admission must keep S1 queued and its token active");
        const auto oldState = runtime.RequestSnapshot(first.generation);
        Check(oldState && oldState->state == RecipeSaveRequestState::Queued &&
                  !oldState->cancellationRequested,
              "S1 must remain uncancelled after injected admission failure");
        Check(runtime.PendingPostActionAuthority(source) == std::optional<std::uint64_t>(7001u),
              "S1 post action must survive all failed admission stages");
        const auto stillFailed = runtime.FindFailedSave(source, first.sourceKey);
        Check(stillFailed && stillFailed->failureId == beforeFailure->failureId,
              "admission failure cannot erase an existing failed snapshot");
        Check(runtime.CancelSubmission(source, second.generation, 2u) ==
                  RecipeSaveCancellationDecision::Cancelled &&
                  runtime.CancelSubmission(source, second.generation, 2u) ==
                      RecipeSaveCancellationDecision::NotFound,
              "S2 rollback is exact and idempotent");
        Check(first.token->load(std::memory_order_acquire) == first.generation,
              "S2 rollback must not invalidate S1 shared generation token");

        auto running = runtime.WaitTakeNext();
        Check(running && running->generation == first.generation &&
                  runtime.MarkReadyToCommit(source, first.generation, 1u) &&
                  runtime.TryBeginCommit(source, first.generation, 1u) ==
                      RecipeSaveCommitDecision::Started,
              "S1 must remain able to render and acquire physical commit authority");
        const auto post = runtime.TakePostAction(source, first.generation, 1u);
        Check(post && post->authority == 7001u &&
                  post->action.kind == fasticc::EditCommitPostActionKind::CloseWindow,
              "surviving post action must remain bound to S1");
        Check(runtime.CompleteCommit(source, first.generation, 1u, true),
              "S1 physical commit must settle after failed S2");
        const auto accounted = runtime.AccountCompletion(
            source, first.generation, 1u, RecipeSaveTerminalKind::Success);
        const auto duplicate = runtime.AccountCompletion(
            source, first.generation, 1u, RecipeSaveTerminalKind::Success);
        Check(accounted.accounted && accounted.remaining == 0u &&
                  !duplicate.accounted && runtime.PendingCount() == 0u,
              "S1 completion must decrement exactly once");
    }

    // Failure while S1 is already rendering must not revoke it.
    {
        fasticc::RecipeSaveRuntime runtime;
        const std::wstring source = L"atomic-rendering.jpg";
        const auto first = runtime.BeginSubmission(source, 10u);
        Check(runtime.EnqueueLatest(MakeResult(source, 10u, first), SamePath),
              "rendering test initial enqueue");
        auto running = runtime.WaitTakeNext();
        const auto second = runtime.BeginSubmission(source, 11u);
        bool caught = false;
        try {
            runtime.EnqueueLatest(MakeResult(source, 11u, second), SamePath,
                RecipeSaveAdmissionFault::AfterLatestReservation);
        } catch (const std::bad_alloc&) {
            caught = true;
        }
        const auto state = runtime.RequestSnapshot(first.generation);
        Check(caught && state && state->state == RecipeSaveRequestState::Rendering &&
                  !state->cancellationRequested,
              "failed S2 cannot cancel an already rendering S1");
        Check(runtime.CancelSubmission(source, second.generation, 11u) ==
                  RecipeSaveCancellationDecision::Cancelled &&
                  runtime.MarkReadyToCommit(source, first.generation, 10u) &&
                  runtime.TryBeginCommit(source, first.generation, 10u) ==
                      RecipeSaveCommitDecision::Started,
              "rendering S1 retains commit authority after S2 rollback");
        Check(runtime.CompleteCommit(source, first.generation, 10u, true) &&
                  runtime.AccountCompletion(source, first.generation, 10u).accounted &&
                  runtime.PendingCount() == 0u,
              "rendering S1 must complete normally");
    }

    // A physical commit that has already started is never rolled back by a
    // failed or successful newer admission, even when its UI owner is stale.
    {
        fasticc::RecipeSaveRuntime runtime;
        const std::wstring source = L"atomic-committing.jpg";
        const auto first = runtime.BeginSubmission(source, 20u);
        Check(runtime.EnqueueLatest(MakeResult(source, 20u, first), SamePath),
              "committing test initial enqueue");
        auto running = runtime.WaitTakeNext();
        Check(runtime.MarkReadyToCommit(source, first.generation, 20u) &&
                  runtime.TryBeginCommit(source, first.generation, 20u) ==
                      RecipeSaveCommitDecision::Started, "S1 must start committing");
        const auto rejected = runtime.BeginSubmission(source, 21u);
        bool caught = false;
        try {
            runtime.EnqueueLatest(MakeResult(source, 21u, rejected), SamePath,
                RecipeSaveAdmissionFault::AfterRevisionReservation);
        } catch (const std::bad_alloc&) {
            caught = true;
        }
        Check(caught && runtime.CancelSubmission(source, rejected.generation, 21u) ==
                  RecipeSaveCancellationDecision::Cancelled &&
                  runtime.TryBeginCommit(source, first.generation, 20u) ==
                      RecipeSaveCommitDecision::AlreadyCommitting,
              "failed admission must preserve in-progress commit authority");
        const auto next = runtime.BeginSubmission(source, 22u);
        Check(runtime.EnqueueLatest(MakeResult(source, 22u, next), SamePath) &&
                  runtime.PendingCount() == 2u,
              "successful supersede must retain old committing request and enqueue S2");
        Check(runtime.RequestCancellation(source, first.generation, 20u) ==
                  RecipeSaveCancellationDecision::CommitInProgress &&
                  next.token->load(std::memory_order_acquire) == next.generation,
              "late cancellation of S1 must not invalidate S2 token");
        Check(runtime.CompleteCommit(source, first.generation, 20u, true),
              "committing S1 must physically complete after S2 is admitted");
        const auto oldDone = runtime.AccountCompletion(
            source, first.generation, 20u, RecipeSaveTerminalKind::Success);
        Check(oldDone.accounted && !oldDone.latestForSource && oldDone.remaining == 1u,
              "old committing completion must not retire newer source ownership");
        auto nextRunning = runtime.WaitTakeNext();
        Check(nextRunning && nextRunning->generation == next.generation &&
                  runtime.MarkReadyToCommit(source, next.generation, 22u) &&
                  runtime.TryBeginCommit(source, next.generation, 22u) ==
                      RecipeSaveCommitDecision::Started,
              "new task must retain valid commit authority");
        Check(runtime.CompleteCommit(source, next.generation, 22u, true) &&
                  runtime.AccountCompletion(source, next.generation, 22u).accounted &&
                  runtime.PendingCount() == 0u &&
                  !runtime.AccountCompletion(source, first.generation, 20u).accounted,
              "both commits must account exactly once");
    }

    // A late rollback/cancellation of S1 must not corrupt S2's shared token.
    {
        fasticc::RecipeSaveRuntime runtime;
        const std::wstring source = L"atomic-cancel-stale.jpg";
        const auto first = runtime.BeginSubmission(source, 30u);
        Check(runtime.EnqueueLatest(MakeResult(source, 30u, first), SamePath),
              "stale cancellation fixture initial enqueue");
        auto oldRunning = runtime.WaitTakeNext();
        const auto next = runtime.BeginSubmission(source, 31u);
        Check(runtime.EnqueueLatest(MakeResult(source, 31u, next), SamePath),
              "newer running supersede must be admitted");
        Check(runtime.RequestCancellation(source, first.generation, 30u) ==
                  RecipeSaveCancellationDecision::AlreadyTerminal &&
                  next.token->load(std::memory_order_acquire) == next.generation,
              "cancel of obsolete S1 must not invalidate admitted S2");
        Check(runtime.AccountCompletion(source, first.generation, 30u).accounted,
              "obsolete rendering task still requires one completion");
        auto newRunning = runtime.WaitTakeNext();
        Check(runtime.MarkReadyToCommit(source, next.generation, 31u) &&
                  runtime.TryBeginCommit(source, next.generation, 31u) ==
                      RecipeSaveCommitDecision::Started,
              "newer S2 must remain committable after obsolete S1 cancellation");
        Check(runtime.CompleteCommit(source, next.generation, 31u, true) &&
                  runtime.AccountCompletion(source, next.generation, 31u).accounted &&
                  runtime.PendingCount() == 0u,
              "newer S2 settles exactly once");
    }
}

void CheckPreparationFailureDoesNotMutateOldRequest() {
    using fasticc::RecipeSavePreparationFault;
    for (const auto fault : {RecipeSavePreparationFault::BeforeRequestRecord,
                             RecipeSavePreparationFault::AfterRequestRecord}) {
        fasticc::RecipeSaveRuntime runtime;
        const std::wstring source = L"record-insert-failure.jpg";
        const auto first = runtime.BeginSubmission(source, 60u);
        Check(runtime.EnqueueLatest(MakeResult(source, 60u, first), SamePath),
              "old save must queue before request-record failure");
        fasticc::EditCommitPostAction action;
        action.kind = fasticc::EditCommitPostActionKind::Navigate;
        Check(runtime.AttachPostActionToLatest(source, 60u, action, 6060u),
              "old navigate post-action must be registered");
        bool threw = false;
        try {
            runtime.BeginSubmission(source, 61u, first.sourceKey, fault);
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        Check(threw && runtime.PendingCount() == 1u &&
                  runtime.IsRevisionQueued(source, 60u, first.sourceKey) &&
                  runtime.PendingPostActionAuthority(source, first.sourceKey) ==
                      std::optional<std::uint64_t>(6060u) &&
                  first.token->load(std::memory_order_acquire) == first.generation,
              "request-record allocation failure must preserve old state and token");
        auto taken = runtime.WaitTakeNext();
        Check(taken && runtime.MarkReadyToCommit(source, first.generation, 60u) &&
                  runtime.TryBeginCommit(source, first.generation, 60u) ==
                      fasticc::RecipeSaveCommitDecision::Started,
              "old task remains committable after request-record fault");
        Check(runtime.CompleteCommit(source, first.generation, 60u, true) &&
                  runtime.AccountCompletion(source, first.generation, 60u).accounted &&
                  runtime.PendingCount() == 0u,
              "request-record failure leaves old task exactly once accounted");
    }
}

void CheckShutdownDropAndRepeatedCancellation() {
    fasticc::RecipeSaveRuntime runtime;
    const std::wstring source = L"shutdown-atomic.jpg";
    const auto first = runtime.BeginSubmission(source, 70u);
    Check(runtime.EnqueueLatest(MakeResult(source, 70u, first), SamePath),
          "shutdown test must queue first request");
    const auto prepared = runtime.BeginSubmission(source, 71u);
    Check(runtime.CancelGenerationsAndDropQueued() == 1u &&
              runtime.CancelGenerationsAndDropQueued() == 0u &&
              runtime.PendingCount() == 0u,
          "shutdown must atomically drop queue once and remain idempotent");
    Check(!runtime.RequestSnapshot(first.generation) &&
              !runtime.RequestSnapshot(prepared.generation) &&
              !runtime.HasQueuedSource(source),
          "shutdown must also retire unpublished source reservations");
    Check(!runtime.AccountCompletion(source, first.generation, 70u).accounted &&
              runtime.CancelSubmission(source, prepared.generation, 71u) ==
                  fasticc::RecipeSaveCancellationDecision::NotFound,
          "late terminal and cancelled reservation cannot decrement twice");
}

void CheckUnpublishedCompletionCannotAccountAdmittedTask() {
    fasticc::RecipeSaveRuntime runtime;
    const std::wstring source = L"unpublished-terminal.jpg";
    const auto first = runtime.BeginSubmission(source, 80u);
    Check(runtime.EnqueueLatest(MakeResult(source, 80u, first), SamePath),
          "initial save must be admitted");
    const auto reserved = runtime.BeginSubmission(source, 81u);
    Check(!runtime.AccountCompletion(source, reserved.generation, 81u).accounted &&
              !runtime.RecordUndeliveredCompletion(source, reserved.generation, 81u) &&
              runtime.PendingCount() == 1u,
          "unpublished S2 cannot consume S1 count or publish completion");
    Check(runtime.CancelSubmission(source, reserved.generation, 81u) ==
              fasticc::RecipeSaveCancellationDecision::Cancelled,
          "stray completion cannot block S2 rollback");
    auto next = runtime.WaitTakeNext();
    Check(next && runtime.MarkReadyToCommit(source, first.generation, 80u) &&
              runtime.TryBeginCommit(source, first.generation, 80u) ==
                  fasticc::RecipeSaveCommitDecision::Started,
          "S1 retains commit authority after stray S2 terminal event");
    Check(runtime.CompleteCommit(source, first.generation, 80u, true) &&
              runtime.AccountCompletion(source, first.generation, 80u).accounted &&
              runtime.PendingCount() == 0u,
          "S1 must settle exactly once");
}

void CheckUnpublishedWorkerEventsDoNotPoisonReservation() {
    fasticc::RecipeSaveRuntime runtime;
    const std::wstring source = L"unpublished-worker-event.jpg";
    const auto first = runtime.BeginSubmission(source, 90u);
    Check(runtime.EnqueueLatest(MakeResult(source, 90u, first), SamePath),
          "S1 must be admitted before S2 premature worker events");
    fasticc::EditCommitPostAction action;
    action.kind = fasticc::EditCommitPostActionKind::CloseWindow;
    Check(runtime.AttachPostActionToLatest(source, 90u, action, 9090u),
          "S1 post action must be registered");

    const auto prepared = runtime.BeginSubmission(source, 91u);
    Check(!runtime.MarkReadyToCommit(source, prepared.generation, 91u),
          "unpublished S2 must not enter ready-to-commit");
    auto premature = MakeResult(source, 91u, prepared);
    Check(!runtime.RecordUndeliveredResult(premature) && premature,
          "unpublished S2 must reject undelivered completion without consuming payload");
    const auto snapshot = runtime.RequestSnapshot(prepared.generation);
    Check(snapshot && snapshot->state == fasticc::RecipeSaveRequestState::Queued &&
              !snapshot->cancellationRequested &&
              runtime.PendingCount() == 1u &&
              runtime.PendingPostActionAuthority(source) == 9090u &&
              first.token->load(std::memory_order_acquire) == first.generation,
          "premature worker events must not poison S2 or alter S1 authority");
    Check(runtime.CancelSubmission(source, prepared.generation, 91u) ==
              fasticc::RecipeSaveCancellationDecision::Cancelled &&
              !runtime.RequestSnapshot(prepared.generation),
          "unpublished S2 remains cancellable with no stranded request");
    auto old = runtime.WaitTakeNext();
    Check(old && runtime.MarkReadyToCommit(source, first.generation, 90u) &&
              runtime.TryBeginCommit(source, first.generation, 90u) ==
                  fasticc::RecipeSaveCommitDecision::Started,
          "S1 remains committable after rejected premature S2 completion");
    Check(runtime.CompleteCommit(source, first.generation, 90u, true) &&
              runtime.AccountCompletion(source, first.generation, 90u).accounted &&
              !runtime.AccountCompletion(source, first.generation, 90u).accounted &&
              runtime.PendingCount() == 0u,
          "S1 completes and accounts exactly once");
}

void CheckLateReadyCannotRegressCommitting() {
    fasticc::RecipeSaveRuntime runtime;
    const std::wstring source = L"late-ready-committing.jpg";
    const auto first = runtime.BeginSubmission(source, 100u);
    Check(runtime.EnqueueLatest(MakeResult(source, 100u, first), SamePath),
          "S1 must enter the queue");
    auto running = runtime.WaitTakeNext();
    Check(running && runtime.MarkReadyToCommit(source, first.generation, 100u) &&
              runtime.TryBeginCommit(source, first.generation, 100u) ==
                  fasticc::RecipeSaveCommitDecision::Started,
          "S1 must acquire irreversible commit ownership");

    const auto second = runtime.BeginSubmission(source, 101u);
    Check(runtime.EnqueueLatest(MakeResult(source, 101u, second), SamePath),
          "S2 must publish a newer same-source generation");
    Check(!runtime.MarkReadyToCommit(source, first.generation, 100u),
          "a late S1 ready event must not restart a committing request");
    const auto snapshot = runtime.RequestSnapshot(first.generation);
    Check(snapshot && snapshot->state == fasticc::RecipeSaveRequestState::Committing,
          "late ready must never regress Committing to Cancelled");
    Check(runtime.CompleteCommit(source, first.generation, 100u, true),
          "S1 physical transaction must remain settleable after supersession");
    const auto firstAccounted = runtime.AccountCompletion(
        source, first.generation, 100u, fasticc::RecipeSaveTerminalKind::Success);
    Check(firstAccounted.accounted && firstAccounted.remaining == 1u &&
              !runtime.AccountCompletion(source, first.generation, 100u).accounted,
          "superseded committing S1 must account exactly once");
    auto next = runtime.WaitTakeNext();
    Check(next && next->generation == second.generation &&
              runtime.MarkReadyToCommit(source, second.generation, 101u) &&
              runtime.TryBeginCommit(source, second.generation, 101u) ==
                  fasticc::RecipeSaveCommitDecision::Started &&
              runtime.CompleteCommit(source, second.generation, 101u, true) &&
              runtime.AccountCompletion(source, second.generation, 101u).accounted &&
              runtime.PendingCount() == 0u,
          "S2 must remain independently settleable");
}

void CheckOrdinaryAdmissionPreservesUnrelatedFailureHistory() {
    fasticc::RecipeSaveRuntime runtime;
    const std::wstring source = L"detached-failed-history.jpg";
    // S2 is merely preparing when a detached older Session's failure
    // reaches its owner. The failure snapshot has an independent authority.
    const auto second = runtime.BeginSubmission(source, 44u);
    fasticc::FailedRecipeSaveSnapshot detached;
    detached.sourcePath = source;
    detached.sourceFileIdentity.valid = true;
    detached.sourceFileIdentity.logicalPathKey = second.sourceKey;
    detached.editSessionSave = true;
    detached.sessionRevision = 43u;
    detached.saveSettings.quickJpegQuality = 71;
    detached.hasSaveSettings = true;
    runtime.StoreFailedSave(detached);
    const auto failure = runtime.FindFailedSave(source, second.sourceKey);
    Check(failure && failure->failureId != 0u &&
              failure->sessionRevision == 43u,
          "independent failed Session must retain an exact failure owner");

    Check(runtime.EnqueueLatest(MakeResult(source, 44u, second), SamePath),
          "ordinary new Session may publish while older failure is retained");
    const auto retainedAfterAdmission = runtime.FindFailedSave(source, second.sourceKey);
    Check(retainedAfterAdmission &&
              retainedAfterAdmission->failureId == failure->failureId &&
              retainedAfterAdmission->saveSettings.quickJpegQuality == 71 &&
              runtime.PendingCount() == 1u,
          "normal admission cannot discard an independent failed edit history");

    auto inFlight = runtime.WaitTakeNext();
    Check(inFlight && runtime.MarkReadyToCommit(source, second.generation, 44u) &&
              runtime.TryBeginCommit(source, second.generation, 44u) ==
                  fasticc::RecipeSaveCommitDecision::Started &&
              runtime.CompleteCommit(source, second.generation, 44u, true),
          "new Session's independent physical commit must complete");
    const auto accounting = runtime.AccountCompletion(
        source, second.generation, 44u, fasticc::RecipeSaveTerminalKind::Success);
    Check(accounting.accounted && accounting.remaining == 0u &&
              !runtime.AccountCompletion(source, second.generation, 44u).accounted,
          "normal Session completes exactly once without affecting failure owner");
    const auto retainedAfterCommit = runtime.FindFailedSave(source, second.sourceKey);
    Check(retainedAfterCommit && retainedAfterCommit->failureId == failure->failureId,
          "committing another Session cannot imply detached history recovery");
    runtime.EraseFailedSaveIfId(source, second.sourceKey, failure->failureId + 1u);
    Check(runtime.FindFailedSave(source, second.sourceKey).has_value(),
          "an unrelated failure authority cannot erase detached recovery data");
    runtime.EraseFailedSaveIfId(source, second.sourceKey, failure->failureId);
    Check(!runtime.HasFailedSaves(),
          "only the exact retained failure owner can explicitly retire history");
}

void CheckTerminalRecordAdmissionFailureKeepsWorkerState() {
    fasticc::RecipeSaveRuntime runtime;
    const std::wstring source = L"terminal-queue-fault.jpg";
    const auto authority = runtime.BeginSubmission(source, 122u);
    Check(runtime.EnqueueLatest(MakeResult(source, 122u, authority), SamePath),
          "completion fault fixture must publish a normal save");
    auto running = runtime.WaitTakeNext();
    Check(running && runtime.MarkReadyToCommit(source, authority.generation, 122u),
          "worker must enter ReadyToCommit before terminal fault injection");

    Check(!runtime.RecordUndeliveredCompletion(
              source, authority.generation, 122u,
              fasticc::RecipeSaveTerminalKind::Undelivered,
              fasticc::RecipeSaveTerminalFault::BeforeQueueInsert),
          "terminal allocation failure must reject the terminal record");
    const auto ready = runtime.RequestSnapshot(authority.generation);
    Check(ready && ready->state == fasticc::RecipeSaveRequestState::ReadyToCommit &&
              !ready->cancellationRequested && !runtime.HasTerminalRecords() &&
              runtime.PendingCount() == 1u,
          "failed terminal publication cannot poison request state or accounting");

    Check(runtime.TryBeginCommit(source, authority.generation, 122u) ==
              fasticc::RecipeSaveCommitDecision::Started &&
              runtime.CompleteCommit(source, authority.generation, 122u, true),
          "worker must still commit after rejected terminal publication");
    Check(runtime.RecordUndeliveredCompletion(
              source, authority.generation, 122u) &&
              !runtime.RecordUndeliveredCompletion(
                  source, authority.generation, 122u),
          "successful terminal publication must reject duplicate records");
    const auto records = runtime.TakeTerminalRecords();
    Check(records.size() == 1u && !runtime.HasTerminalRecords(),
          "one terminal record is delivered to the owner");
    const auto completion = runtime.AccountTerminalRecord(records.front());
    Check(completion.accounted && completion.remaining == 0u &&
              !runtime.AccountTerminalRecord(records.front()).accounted &&
              runtime.PendingCount() == 0u,
          "terminal completion accounts exactly once after injected allocation failure");
}

int main() {
    CheckTerminalRecordAdmissionFailureKeepsWorkerState();
    CheckOrdinaryAdmissionPreservesUnrelatedFailureHistory();
    fasticc::RecipeSaveRuntime runtime;

    CheckLateReadyCannotRegressCommitting();
    CheckUnpublishedWorkerEventsDoNotPoisonReservation();
    CheckUnpublishedCompletionCannotAccountAdmittedTask();
    CheckPreparationFailureDoesNotMutateOldRequest();
    CheckShutdownDropAndRepeatedCancellation();
    CheckOrdinaryAdmissionAtomicity();
    CheckCommitCancellationWins();
    CheckCommitWinsCancellationCompletes();
    CheckUndeliveredResultPayload();
    CheckCommittingReservationSurvivesShutdownCancellation();
    CheckUnqueuedReservationIsRetired();
    CheckEnqueueFailureReservationRollback();
    CheckLogicalPathKeyControlsSourceAliasing();
    CheckRealCommitBoundaryWithTransaction();

    const auto firstAuthority = runtime.BeginSubmission(L"a.jpg", 1u);
    Check(firstAuthority.generation > 0u && firstAuthority.token,
          "submission must receive a generation token");
    Check(!runtime.IsRevisionQueued(L"a.jpg", 1u),
          "pre-enqueue reservation must not publish queued revision");
    runtime.EnqueueLatest(MakeResult(L"a.jpg", 1u, firstAuthority), SamePath);
    Check(runtime.IsRevisionQueued(L"a.jpg", 1u), "admitted revision must be tracked");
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
        const auto second = supersedeRuntime.BeginSubmission(L"supersede.jpg", 2u);
        Check(supersedeRuntime.PendingPostActionAuthority(L"supersede.jpg") == pendingAuthority,
              "pre-enqueue reservation must preserve old post-action registration");
        Check(supersedeRuntime.EnqueueLatest(
                  MakeResult(L"supersede.jpg", 2u, second), SamePath),
              "new same-source admission must succeed");
        Check(!supersedeRuntime.PendingPostActionAuthority(L"supersede.jpg"),
              "successful same-source admission retires the old post action");
    }

    fasticc::FailedRecipeSaveSnapshot failure;
    failure.sourcePath = L"failed.jpg";
    failure.editSessionSave = true;
    failure.overwriteRequested = true;
    failure.editSessionState.crop.quarterTurns = 1;
    runtime.StoreFailedSave(failure);
    Check(runtime.HasFailedSaves() && runtime.FailedSaveCount() == 1u,
          "failed save snapshot must be runtime-owned");
    const auto foundFailed = runtime.FindFailedSave(L"failed.jpg");
    Check(foundFailed.has_value() && foundFailed->editSessionSave &&
              foundFailed->editSessionState.crop.quarterTurns == 1,
          "FindFailedSave must expose detached EditSession failure metadata");
    Check(runtime.FailedSaveSnapshots().size() == 1u,
          "failed save snapshots must be readable without exposing the map");
    runtime.EraseFailedSave(L"failed.jpg");
    Check(!runtime.HasFailedSaves() && !runtime.FindFailedSave(L"failed.jpg").has_value(),
          "failed save erase must update runtime state");

    {
        fasticc::RecipeSaveRuntime previewRuntime;
        const auto authority = previewRuntime.BeginSubmission(L"pending-preview.jpg", 99u);
        auto pending = MakeResult(L"pending-preview.jpg", 99u, authority);
        const auto makeIdentity = [](DWORD volume, std::uint64_t index) {
            fasticc::FileIdentityRecord id{};
            id.valid = true;
            id.volumeSerialNumber = volume;
            id.hasStableFileId = true;
            id.fileIndex = index;
            id.fileSize = 1024u;
            id.hasChangeTime = true;
            id.changeTime = 1000;
            return id;
        };
        pending->sourceFileIdentity = makeIdentity(101u, 202u);
        auto preview = std::make_shared<fasticc::DecodedImage>();
        preview->width = 16u;
        preview->height = 12u;
        pending->pendingPreview = preview;
        Check(previewRuntime.EnqueueLatest(std::move(pending), SamePath),
              "pending preview test must enqueue");
        Check(previewRuntime.PendingPreviewForSource(
                  L"pending-preview.jpg", makeIdentity(101u, 202u)) == preview,
              "PendingPreviewForSource must return exact pending preview for matching identity");
        Check(previewRuntime.PendingPreviewForSource(
                  L"pending-preview.jpg", fasticc::FileIdentityRecord{}) == nullptr,
              "PendingPreviewForSource must fail-closed on invalid current identity");
        auto unstableIdentity = makeIdentity(101u, 202u);
        unstableIdentity.hasStableFileId = false;
        Check(previewRuntime.PendingPreviewForSource(
                  L"pending-preview.jpg", unstableIdentity) == nullptr,
              "PendingPreviewForSource must fail-closed when stable file id is missing");
        Check(previewRuntime.PendingPreviewForSource(
                  L"pending-preview.jpg", makeIdentity(999u, 202u)) == nullptr,
              "PendingPreviewForSource must reject mismatched file identity");
        previewRuntime.CancelSubmission(L"pending-preview.jpg", authority.generation, 99u);
        Check(previewRuntime.PendingPreviewForSource(
                  L"pending-preview.jpg", makeIdentity(101u, 202u)) == nullptr,
              "PendingPreviewForSource must reject cancelled request");
    }

    // A failed retry admission must not publish a new generation token or
    // cancel an older queued request for the same logical source.  Successful
    // admission performs the token switch and queue replacement together.
    {
        fasticc::RecipeSaveRuntime admission;
        const auto oldAuthority = admission.BeginSubmission(L"retry-owned.jpg", 17u);
        Check(admission.EnqueueLatest(
                  MakeResult(L"retry-owned.jpg", 17u, oldAuthority), SamePath),
              "older request must be enqueued before retry admission test");
        fasticc::EditCommitPostAction oldPostAction;
        oldPostAction.kind = fasticc::EditCommitPostActionKind::Navigate;
        Check(admission.AttachPostActionToLatest(
                  L"retry-owned.jpg", 17u, oldPostAction, 1700u),
              "S1 retains a post action while retry admission is prepared");
        fasticc::FailedRecipeSaveSnapshot failed;
        failed.sourcePath = L"retry-owned.jpg";
        failed.sourceFileIdentity.valid = true;
        failed.sourceFileIdentity.logicalPathKey = oldAuthority.sourceKey;
        failed.sessionRevision = 18u;
        failed.editSessionSave = true;
        admission.StoreFailedSave(failed);
        const auto retained = admission.FindFailedSave(
            L"retry-owned.jpg", oldAuthority.sourceKey);
        Check(retained.has_value() && retained->failureId != 0u,
              "retained retry fixture must have generation-independent failure ID");
        const auto previousToken = oldAuthority.token->load(std::memory_order_acquire);
        auto stale = *retained;
        stale.failureId += 1u;
        Check(!admission.EnqueueFailedSessionRetry(
                  stale, std::make_unique<fasticc::RecipeSaveAsyncResult>(), SamePath),
              "stale retry must fail before generation publication");
        Check(oldAuthority.token->load(std::memory_order_acquire) == previousToken &&
                  admission.PendingCount() == 1u &&
                  admission.HasFailedSaves(),
              "rejected retry retains old queue, token, and failure record");
        // A zero ID must not be treated as wildcard authority for the
        // current source's failure record, even when its other fields match.
        auto untracked = *retained;
        untracked.failureId = 0u;
        Check(!admission.EnqueueFailedSessionRetry(
                  untracked, std::make_unique<fasticc::RecipeSaveAsyncResult>(), SamePath),
              "retry without a tracked failureId cannot consume retained snapshot");
        const auto stillRetained = admission.FindFailedSave(
            L"retry-owned.jpg", oldAuthority.sourceKey);
        Check(stillRetained && stillRetained->failureId == retained->failureId &&
                  admission.PendingCount() == 1u &&
                  oldAuthority.token->load(std::memory_order_acquire) == previousToken,
              "untracked retry preserves S1 and the exact existing failure record");
        for (auto fault : {
                fasticc::RecipeSaveAdmissionFault::BeforeQueueInsert,
                fasticc::RecipeSaveAdmissionFault::AfterQueueInsert,
                fasticc::RecipeSaveAdmissionFault::AfterRevisionReservation,
                fasticc::RecipeSaveAdmissionFault::AfterLatestReservation}) {
            bool injected = false;
            try {
                admission.EnqueueFailedSessionRetry(
                    *retained, std::make_unique<fasticc::RecipeSaveAsyncResult>(),
                    SamePath, nullptr, fault);
            } catch (const std::bad_alloc&) {
                injected = true;
            }
            const auto preserved = admission.FindFailedSave(
                L"retry-owned.jpg", oldAuthority.sourceKey);
            Check(injected && preserved &&
                      preserved->failureId == retained->failureId &&
                      admission.PendingCount() == 1u &&
                      admission.PendingPostActionAuthority(L"retry-owned.jpg") == 1700u &&
                      oldAuthority.token->load(std::memory_order_acquire) == previousToken,
                  "retry allocation fault preserves old request, post action, token and failure");
        }
        fasticc::RecipeSaveSubmissionAuthority newAuthority;
        Check(admission.EnqueueFailedSessionRetry(
                  *retained, std::make_unique<fasticc::RecipeSaveAsyncResult>(),
                  SamePath, &newAuthority),
              "valid retry must atomically replace old queued request");
        Check(newAuthority.generation != oldAuthority.generation &&
                  oldAuthority.token->load(std::memory_order_acquire) == newAuthority.generation &&
                  admission.PendingCount() == 1u && !admission.HasFailedSaves() &&
                  !admission.PendingPostActionAuthority(L"retry-owned.jpg"),
              "successful retry publishes new token and retires old queue/action once");
        const auto taken = admission.WaitTakeNext();
        Check(taken && taken->generation == newAuthority.generation &&
                  taken->recipeRevision == 18u,
              "the replacement retry is the only remaining queue item");
    }

    // The same retry owner handles legacy EditRecipe failures, but only
    // detached DocumentSession saves may expose a pending edited preview.
    {
        fasticc::RecipeSaveRuntime legacyRetry;
        fasticc::FailedRecipeSaveSnapshot failed;
        failed.sourcePath = L"legacy-retry.jpg";
        failed.sourceFileIdentity.valid = true;
        failed.sourceFileIdentity.hasStableFileId = true;
        failed.sourceFileIdentity.volumeSerialNumber = 31u;
        failed.sourceFileIdentity.fileIndex = 77u;
        failed.sessionRevision = 8u;
        failed.recipe.revision = 8u;
        failed.saveSettings.quickJpegQuality = 76;
        failed.hasSaveSettings = true;
        failed.undoPreview = std::make_shared<fasticc::DecodedImage>();
        legacyRetry.StoreFailedSave(failed);
        const auto snapshot = legacyRetry.FindFailedSave(L"legacy-retry.jpg");
        Check(snapshot && snapshot->failureId != 0u,
              "legacy retry failure retains a tracked failure ID");
        Check(legacyRetry.EnqueueFailedSessionRetry(
                  *snapshot, std::make_unique<fasticc::RecipeSaveAsyncResult>(), SamePath),
              "legacy retry must share the atomic handoff path");
        const auto task = legacyRetry.WaitTakeNext();
        Check(task && !task->editSessionSave && task->recipeRevision == 8u &&
                  task->saveSettings.quickJpegQuality == 76 &&
                  task->pendingPreview == nullptr &&
                  !legacyRetry.HasFailedSaves(),
              "legacy retry preserves frozen recipe settings without exposing stale undo preview");
    }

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
