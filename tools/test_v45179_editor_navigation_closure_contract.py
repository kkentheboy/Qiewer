#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
read = lambda rel: (ROOT / rel).read_text(encoding="utf-8-sig")
main = read("src/main.cpp")
edit_h = read("src/edit_session.h")
edit_cpp = read("src/edit_session.cpp")
matrix = read("docs/ASYNC_OWNERSHIP_MATRIX.md")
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

# Rail animation is a left-surface presentation concern and is no longer gated by
# the bottom toolbar's content-collapse phase.
layout = body(main, "void LayoutEditorToolRailForVisualTick()")
assert "EditorToolRailAnimatedRect()" in layout
assert "MoveControlIfChanged" in layout
assert "SetControlVisibleIfChanged" in layout
prime = body(main, "void PrimeEditorToolRailForEntryAnimation()")
assert "LayoutEditorToolRailForVisualTick();" in prime
advance = body(main, "void AdvanceUiFeedbackFrame(ULONGLONG nowMs)")
assert "LayoutEditorToolRailForVisualTick();" in advance
finish = body(main, "void FinishTransientLayoutVisualsForInput()")
assert "LayoutEditorToolRailForVisualTick();" in finish

# Edit inspection is presentation-only. Ctrl+H/H suppress edit-canvas overlays while
# keeping editor chrome/session/history intact, and crop H reuses the EditSession
# geometry implementation without checkpointing or mutating dirty/history state.
paint_at = main.index("const bool showEditDifference")
paint = main[paint_at:paint_at + 5200]
assert "const bool editInspectionPresentation = showEditDifference || showEditOriginal" in paint
assert "if (!editInspectionPresentation) DrawCropDiscardVisualOverlay();" in paint
assert "if (!editInspectionPresentation && IsCropMode()) DrawCropOverlay(destination);" in paint
assert "if (!editInspectionPresentation && IsRedactMode()) DrawRedactOverlay();" in paint
assert "showEditDifference && editDifferenceImage_" in paint
crop_result = body(main, "std::shared_ptr<DecodedImage> CurrentEditDifferenceResult()")
assert "RenderCropTransformPreview" in crop_result
assert "kEditDifferenceGeometryEdge = 1600u" in crop_result
assert "BuildPreviewProxy" in crop_result
assert "crop.scale = 1.0" in crop_result
assert "if (!bounded) return {};" in crop_result
assert "transformed ? transformed" not in crop_result
assert "Checkpoint(" not in crop_result
assert "dirty_" not in crop_result
assert "cropHasSelection_" in crop_result
assert "RenderCropTransformPreview" in edit_h
assert "return ApplyCropTransform(source, crop" in edit_cpp

# Explorer cache pixels are thumbnail-wall data only. Badge absence is not enough to
# authorize main-canvas promotion; provenance is explicit and checked by FastBrowse.
assert "enum class ThumbnailPixelProvenance" in main
assert "QiewerClean" in main and "ExplorerCache" in main
feedback = body(main, "void StartFastBrowseFeedbackWorker()", "bool EnsureFastBrowseFeedbackWorkerStarted()")
assert "cached->second.provenance == ThumbnailPixelProvenance::QiewerClean" in feedback
assert "DecodeExplorerCachedThumbnail(" not in feedback
assert "TaskPriority::Normal" in feedback
assert "TaskPriority::Interactive" not in feedback
prefetch = body(main, "void StartPrefetchWorker()", "void RequestPrefetchWorkersStop()")
assert "explorerCachePixels ? ThumbnailPixelProvenance::ExplorerCache" in prefetch
assert ": ThumbnailPixelProvenance::QiewerClean" in prefetch

# The newly introduced async feedback path has an explicit architecture owner/cancel/
# commit/shutdown row rather than becoming an undocumented second browse authority.
assert "rapid-navigation sampled feedback" in matrix
assert "fastBrowseFeedbackSession_" in matrix
assert "shared-pool work at `Normal`" in matrix

print("PASS: Qiewer 4.5.184 edit/rapid-navigation closure contract")
