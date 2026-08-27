#include "edit_workspace_runtime.h"

#include <cstdlib>
#include <iostream>

namespace {

void Check(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

}  // namespace

int main() {
    fasticc::EditWorkspaceRuntime runtime;

    runtime.BeginWorkspace(nullptr, L"source.png", {});
    Check(runtime.Active(), "workspace should become active");
    Check(runtime.SourcePath() == L"source.png", "workspace should own source path");
    Check(!runtime.SaveBusy(), "new workspace should not be saving");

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
    runtime.RequestExitAfterSave();
    Check(runtime.SaveBusy() && runtime.ExitAfterSave(), "save/exit request should be runtime-owned");
    runtime.MarkSaveFailed();
    Check(!runtime.SaveBusy() && !runtime.ExitAfterSave(), "save failure should clear save/exit state");

    runtime.RequestExitAfterSave();
    Check(runtime.ConsumeExitAfterSave(), "requested exit should be consumable exactly once");
    Check(!runtime.ConsumeExitAfterSave(), "exit request should be cleared after consume");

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
    runtime.SetClosing(true);
    Check(!runtime.CanCommitPrepare(closing), "closing must block prepare commit");

    runtime.SetClosing(false);
    runtime.SetWindowAlive(false);
    const auto deadWindow = runtime.BeginPrepare(L"D");
    Check(!runtime.CanCommitPrepare(deadWindow), "dead window must block prepare commit");

    std::cout << "PASS: edit workspace behavior runtime\n";
    return 0;
}
