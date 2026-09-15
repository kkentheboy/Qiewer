#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
read = lambda rel: (ROOT / rel).read_text(encoding="utf-8-sig")
main = read("src/main.cpp")
edit_inc = read("src/viewer_app_edit.inc")
version = read("version.iss")


def body(source: str, signature: str, next_signature: str | None = None) -> str:
    start = source.index(signature)
    if next_signature:
        return source[start:source.index(next_signature, start + len(signature))]
    brace = source.index("{", start)
    depth = 0
    for i in range(brace, len(source)):
        if source[i] == "{":
            depth += 1
        elif source[i] == "}":
            depth -= 1
            if depth == 0:
                return source[start:i + 1]
    raise AssertionError(signature)


assert '#define QiewerVersion "4.5.184"' in version

# Edit rail entry: panel and child controls use the same animated geometry, but
# child HWNDs are pre-painted while the whole rail is still offscreen. This
# prevents late icon/text pop-in without ever letting buttons precede the panel.
rail = body(edit_inc, "D2D1_RECT_F EditorToolRailAnimatedRect() const noexcept")
assert "travel" in rail and "EaseOutCubic" in rail
chrome = body(main, "void DrawEditorWorkspaceChrome()")
assert "DrawSharedPanelChrome(EditorToolRailAnimatedRect()" in chrome
rail_tick = body(main, "void LayoutEditorToolRailForVisualTick()")
assert "EditorToolRailAnimatedRect()" in rail_tick
assert "MoveControlIfChanged" in rail_tick and "SetControlVisibleIfChanged" in rail_tick
prime = body(main, "void PrimeEditorToolRailForEntryAnimation()")
assert "editWorkspaceEnterVisualActive_" in prime
assert "LayoutEditorToolRailForVisualTick();" in prime
assert "RDW_UPDATENOW" in prime
assert all(token in prime for token in (
    "editorToolAutoButton_", "editorToolColorButton_", "editorToolCropButton_",
    "editorToolMaskButton_", "editorToolAnnotationButton_"))
enter = body(main, "bool EnterEditWorkspace()", "void HandleEditWorkspacePrepared(")
assert enter.index("editWorkspaceEnterVisualStartedAt_") < enter.index("LayoutToolbarButtons();")
assert enter.index("LayoutToolbarButtons();") < enter.index("PrimeEditorToolRailForEntryAnimation();")

# Difference heatmap is a generic reusable module. Compare and Edit both call it.
assert "BuildCompareDifferenceHeatmap" not in main
assert "CreateCompareDifferenceBitmap" not in main
heatmap = body(main, "std::shared_ptr<DecodedImage> BuildDifferenceHeatmap(")
assert "kDifferenceMaximumEdge = 1600u" in heatmap
edit_result = body(main, "std::shared_ptr<DecodedImage> CurrentEditDifferenceResult()")
assert "RenderCropTransformPreview" in edit_result
assert "cropHasSelection_" in edit_result
assert "kEditDifferenceGeometryEdge = 1600u" in edit_result
assert "BuildPreviewProxy" in edit_result
assert "crop.scale = 1.0" in edit_result
edit_diff = body(main, "bool BeginEditDifferencePreview()")
assert "CurrentEditDifferenceResult()" in edit_diff
assert "BuildDifferenceHeatmap(editedResult, editWorkspaceRuntime_.OriginalPreview())" in edit_diff
compare_diff = body(main, "bool BeginCompareDifferencePreview()")
assert "BuildDifferenceHeatmap(" in compare_diff

keys = body(main, "void HandleKey(WPARAM key)")
edit_block = keys[keys.index("if (editWorkspaceRuntime_.Active())") : keys.index("// H is a true hold preview in Compare")]
assert "if (key == 'H')" in edit_block
assert "ToggleEditOriginalInspection();" in edit_block
assert "BeginEditDifferencePreview()" in edit_block
keyup = body(main, "void HandleKeyUp(WPARAM key)")
assert "editDifferenceKeyDown_ = false" in keyup
assert "editOriginalToggleKeyDown_ = false" in keyup

# Ctrl+H and H are display-only. The normal draw path chooses diagnostic/original
# bitmaps before the rendered edit bitmap without touching session state.
paint_start = main.index("const bool showEditDifference")
paint = main[paint_start:paint_start + 5200]
assert "editDifferenceBitmap_" in paint
assert "editEffectsHidden_" in paint and "editOriginalInspectBitmap_" in paint
assert "DestinationRectForInspectionImage" in paint
assert "editInspectionPresentation" in paint
assert "!editInspectionPresentation && IsCropMode()" in paint
assert "!editInspectionPresentation && IsRedactMode()" in paint
refresh = body(main, "bool RefreshEditSessionPreview()", "bool EnsureEditorAutoOptimizePlan()")
assert "RefreshEditInspectionAfterMutation();" in refresh

# Held-key navigation is atomic: the old complete frame stays until replacement.
load = body(main, "void LoadCurrent(bool deferRawNavigation = false)", "void DispatchPendingRawNavigation()")
assert "prevPixels" not in load
assert "Navigation is an atomic presentation hand-off" in load
assert "deferBurstPreview" not in load
assert "deferSingleRaw = rawPath && deferRawNavigation && !navigationState_.fast" in load
assert "fastBrowsePreview ? kFastBrowsePreviewEdge" in load
navigate = body(main, "void Navigate(int direction)", "void NavigateToBoundaryImage(bool last)")
assert "DemoteCurrentDetailToInteractiveProxyForGesture();" not in navigate
navigate_to = body(main, "void NavigateTo(size_t index)", "void NavigateSingleComparePane(int direction)")
assert "DemoteCurrentDetailToInteractiveProxyForGesture();" not in navigate_to

# Fast frames are fitted rather than presented at 1:1, then promoted after settle.
reset = body(main, "void ResetViewForNewImage(bool forceFastBrowseFit = false)")
assert "!forceFastBrowseFit &&" in reset
assert "pendingDefaultView_ = forceFastBrowseFit ? false" in reset
ready = body(main, "void HandleAsyncImageReady(AsyncLoadResult* rawResult)", "bool SignalUiTerminalMessage(")
assert "ResetViewForNewImage(result->fastBrowsePreview);" in ready
settled = body(main, "bool CurrentBrowseProxyNeedsSettledPromotion(UINT& requestedEdge) const")
assert "currentEdge <= kFastBrowsePreviewEdge" in settled

# Held-key feedback has its own sampled worker. One active tiny decode is allowed
# to finish while pending targets collapse to latest-only, so key-repeat cannot
# continuously cancel every frame. Main-canvas feedback stays clean: Qiewer's
# own unbadged thumbnail cache -> Explorer cache-only thumbnail -> embedded
# thumbnail -> bounded decode. Explorer cache pixels are transient feedback only;
# they never become a final-quality current image.
queue_feedback = body(main, "bool QueueFastBrowseFeedback(", "bool ArmBrowseSettleTimer(")
assert "fastBrowseFeedbackPending_ = FastBrowseFeedbackRequest" in queue_feedback
assert "one active decode" in queue_feedback.lower()
feedback_worker = body(main, "void StartFastBrowseFeedbackWorker()", "bool EnsureFastBrowseFeedbackWorkerStarted()")
assert 'L"qiewer-thumbnail-cache"' in feedback_worker
assert "cached->second.provenance == ThumbnailPixelProvenance::QiewerClean" in feedback_worker
assert "!cached->second.alreadyBadged" in feedback_worker
assert "TaskPriority::Normal" in feedback_worker
assert "TaskPriority::Interactive" not in feedback_worker
assert "DecodeEmbeddedThumbnailForFastBrowse(" in feedback_worker
assert "DecodePath(" in feedback_worker
assert "DecodeExplorerCachedThumbnail(" in feedback_worker
assert 'result->decodeSource = L"explorer-cache-only"' in feedback_worker
assert "const bool transientHeavy = IsPsdExtension(request.path)" in feedback_worker
assert "if (!result->image && !transientHeavy && !cancelled())" in feedback_worker
commit_feedback = body(main, "bool CommitFastBrowseFeedbackAtomic(", "void HandleAsyncImageReady(")
assert "result.generation <= fastBrowseFeedbackPresentedGeneration_" in commit_feedback
assert "currentImageMatchesSource_ = matchesLogicalTarget" in commit_feedback
assert "fitMode_ = true" in commit_feedback
end_hold = body(main, "void EndBrowseKeyHold(WPARAM key)", "void HandleKeyUp(WPARAM key)")
# A release is also the boundary of a rapid series of discrete taps.  It only
# arms the settle window; foreground promotion happens from the settle timer so
# a just-finished stale proxy cannot flash between taps.
assert "ArmBrowseSettleTimer(kBrowseSettleDelayMs);" in end_hold
assert "LoadCurrent(false);" not in end_hold
assert "InvalidateFastBrowseFeedbackSession();" not in end_hold
settle_timer_start = main.index("if (wParam == kBrowseSettleTimerId)")
settle_timer = main[settle_timer_start:settle_timer_start + 900]
assert "finalTargetNeedsForeground" in settle_timer
assert "LoadCurrent(false);" in settle_timer
assert "InvalidateFastBrowseFeedbackSession();" in settle_timer
foreground_worker = body(main, "void StartLoadWorkers()", "void RequestLoadWorkersStop()")
fast_fallback = foreground_worker[foreground_worker.index("if (request.fastBrowsePreview"):]
assert "DecodeEmbeddedThumbnailForFastBrowse(" in fast_fallback
assert "DecodeExplorerCachedThumbnail(" not in fast_fallback.split("} else {", 1)[0]
explorer = body(main, "HRESULT DecodeExplorerCachedThumbnail(", "HRESULT DecodeShellThumbnail(")
assert "WTS_INCACHEONLY" in explorer
prefetch = body(main, "void StartPrefetchWorker()", "void RequestPrefetchWorkersStop()")
assert "DecodeExplorerCachedThumbnail(" in prefetch
assert "ThumbnailPixelProvenance::ExplorerCache" in prefetch
assert "ThumbnailPixelProvenance::QiewerClean" in prefetch
proactive_prefetch = body(main, "void QueueProactiveFolderPrefetch()", "void QueueAdjacentPrefetch()")
assert "if (navigationState_.fast && IsPsdExtension(candidate)) continue;" in proactive_prefetch
deferred = main[main.index("previewRoute.route == qiewer::integration::BrowseRoute::DeferredPreview2D"):main.index("FileIdentityRecord cachedIdentity{};")]
assert "if (navigationState_.fast)" in deferred
assert "const bool feedbackQueued = QueueFastBrowseFeedback(path, generation);" in deferred
assert deferred.index("QueueFastBrowseFeedback(path, generation)") < deferred.index("imageLoad_.SetForegroundActive(false);") < deferred.index("return;")


# The previous repair plan also required enough provenance to diagnose RAW and
# thumbnail-cache routing without reproducing the failure interactively.
raw_worker = read("src/raw_worker.cpp")
assert 'L"RAW_CANDIDATE"' in raw_worker
assert "best.precision" in raw_worker and "best.components" in raw_worker and "best.sofMarker" in raw_worker
assert 'L"THUMBNAIL_CACHE"' in main and 'L"source=explorer-cache edge="' in main

print("PASS: Qiewer 4.5.184 editor inspection + rapid navigation contract")
