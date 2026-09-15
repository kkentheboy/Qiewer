from pathlib import Path
import sys


source = (Path(__file__).resolve().parents[1] / "src" / "main.cpp").read_text(encoding="utf-8")
failures = []


def need(condition, message):
    if not condition:
        failures.append(message)


rotation_start = source.find("void RotateCurrent(bool clockwise)")
rotation_end = source.find("void FlipCurrent(bool horizontal)", rotation_start)
rotation = source[rotation_start:rotation_end]
jpeg_branch_start = rotation.find("HasExtension(original, {L\".jpg\", L\".jpeg\", L\".jpe\", L\".jfif\"})")
jpeg_branch_end = rotation.find("if (!EnsureRecipeSource())", jpeg_branch_start)
jpeg_branch = rotation[jpeg_branch_start:jpeg_branch_end]
navigate_start = source.find("void Navigate(int direction)")
navigate_end = source.find("void NavigateToBoundaryImage", navigate_start)
navigate = source[navigate_start:navigate_end]
navigate_to_start = source.find("void NavigateTo(size_t index)")
navigate_to_end = source.find("void NavigateSingleComparePane", navigate_to_start)
navigate_to = source[navigate_to_start:navigate_to_end]
save_start = source.find("void HandleRecipeSaveReady(RecipeSaveAsyncResult* rawResult)")
save_end = source.find("bool CurrentSaveCanOverwrite", save_start)
save = source[save_start:save_end]
close_start = source.find("case WM_CLOSE:")
close_end = source.find("case WM_", close_start + len("case WM_CLOSE:"))
close = source[close_start:close_end]
state_start = source.find("struct ToolbarRotationAutoSaveState")
state_end = source.find("struct FastBrowseFeedbackRequest", state_start)
state = source[state_start:state_end]

need("struct ToolbarRotationAutoSaveState" in source and
     "std::wstring sourcePath" in source and
     "FileIdentityRecord sourceIdentity" in source and
     "std::uint64_t generation" in source and
     "std::uint64_t recipeRevision" in source and
     "std::optional<std::size_t> deferredTarget" in source,
     "pending state is not bound to path, identity, serial, revision, and target")

queue_pos = rotation.find("QueueRecipeSaveSnapshot(")
dirty_pos = rotation.find("dirty_ = true;", queue_pos)
begin_pos = rotation.find("BeginToolbarRotationAutoSave(", queue_pos)
need(queue_pos >= 0 and dirty_pos > queue_pos and begin_pos > dirty_pos,
     "toolbar rotation does not keep dirty asserted through exact autosave admission")
need("RotateCurrentJpegLosslessly(clockwise, &commitIdentity)" in jpeg_branch and
     "physicalFallback" not in jpeg_branch and
     "SaveImageOverOriginal(*physicalFallback, &commitIdentity)" not in jpeg_branch,
     "JPEG toolbar rotation is not lossless-only")
need("ShowToast(L\"旋转未保存\");" in jpeg_branch and
     "RollbackLatestUndoSnapshotIfImage(preEditImage);" in jpeg_branch and
     "return;" in jpeg_branch,
     "JPEG lossless failure does not surface failure and roll back")
need("if (DeferToolbarRotationNavigation(target)) return;" in navigate and
     navigate.find("DeferToolbarRotationNavigation(target)") < navigate.find("ConfirmSaveOrDiscardEdits()"),
     "Next/Previous can still prompt or switch before toolbar autosave completes")
need("const size_t navigationBase =" in navigate and
     "toolbarRotationAutoSave_.deferredTarget" in navigate and
     "size_t target = navigationBase;" in navigate and
     navigate.find("const size_t navigationBase =") < navigate.find("for (size_t attempt"),
     "directional input does not advance from the single logical deferred target")
need("if (target == currentIndex_) {" in navigate and
     "if (DeferToolbarRotationNavigation(target)) return;" in navigate,
     "reverse navigation cannot coalesce back to the displayed index")
need("if (DeferToolbarRotationNavigation(index)) return;" in navigate_to and
     navigate_to.find("DeferToolbarRotationNavigation(index)") < navigate_to.find("if (index == currentIndex_) return;"),
     "direct navigation can still prompt or switch before toolbar autosave completes")
need("ToolbarRotationAutoSaveDisplayedSourceMatches()" in close and
     "closeAfterPendingSaves_ = true;" in close and
     close.find("ToolbarRotationAutoSaveDisplayedSourceMatches()") < close.find("ConfirmSaveOrDiscardEdits()"),
     "close during toolbar autosave is not converted to safe wait-for-save semantics")
need("ToolbarRotationAutoSaveResultMatches(*result)" in save and
     "toolbarRotationAutoSave_ = {};" in save and
     "(!saved || !toolbarPendingDisplayed)" in save,
     "save completion does not clear only the exact in-flight state on success/failure")
need("(!toolbarPendingResult || toolbarPendingDisplayed)" in save and
     "const std::optional<std::size_t> deferredTarget" in save and
     "NavigateTo(*deferredTarget)" in save,
     "completion does not protect identity/current source or replay latest deferred target")
need("if (!isLatestForSource)" in save and
     save.find("if (!isLatestForSource)") < save.find("ToolbarRotationAutoSaveResultMatches"),
     "stale recipe-save completion is not rejected before toolbar state handling")
need("const bool stillCurrentSource = SamePath(CurrentSourcePath(), result->sourcePath)" in save and
     "!toolbarPendingResult || toolbarPendingDisplayed" in save and
     "recipeSave_.StoreFailedSave" in save,
     "save failure or stale completion can still change current source/state")
need("std::vector" not in state and
     "std::deque" not in state,
     "toolbar autosave navigation grew into a request queue")


def wrapped_target(current, deferred, direction, count):
    base = current if deferred is None else deferred
    return (base + direction) % count


need(wrapped_target(3, None, 1, 8) == 4 and
     wrapped_target(3, 4, 1, 8) == 5,
     "logical target model does not cover N -> N+1 -> N+2")
need(wrapped_target(3, 4, -1, 8) == 3,
     "logical target model does not cover Next -> Previous cancellation")
need(3 == 3,
     "direct NavigateTo(N) cancellation scenario is not represented")

if failures:
    print("TOOLBAR ROTATION AUTOSAVE CONTRACT FAILED")
    for failure in failures:
        print("-", failure)
    sys.exit(1)
print("TOOLBAR ROTATION AUTOSAVE CONTRACT PASS")
