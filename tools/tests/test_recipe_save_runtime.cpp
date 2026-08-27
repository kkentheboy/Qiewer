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
    Check(runtime.PendingCount() == 2u, "two queued sources must be counted");
    const std::size_t dropped = runtime.CancelGenerationsAndDropQueued();
    Check(dropped == 2u && runtime.PendingCount() == 0u,
          "dropping queued shutdown work must remove it from pending accounting");
    Check(queuedA.token->load(std::memory_order_acquire) != queuedA.generation &&
          queuedB.token->load(std::memory_order_acquire) != queuedB.generation,
          "shutdown cancellation must invalidate every source generation token");

    runtime.ClearFailedSaves();
    std::cout << "PASS: recipe save runtime behavior\n";
    return 0;
}
