#include "recipe_save_runtime.h"

#include <cstdlib>
#include <iostream>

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
}

int main() {
    fasticc::RecipeSaveRuntime runtime;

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
