#!/usr/bin/env python3
"""Keep deferred 2D navigation tied to its committed presentation identity."""

from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8-sig")


def body(source: str, signature: str, next_signature: str | None = None) -> str:
    start = source.index(signature)
    if next_signature:
        return source[start:source.index(next_signature, start + len(signature))]
    brace = source.index("{", start)
    depth = 0
    for index in range(brace, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise AssertionError(signature)


# Deferred PreviewCore formats remain in the ordinary Image2D browse chain.
ordinary = body(MAIN, "bool IsOrdinary2DBrowsePath(")
assert "BrowseRoute::DeferredPreview2D" in ordinary
navigate = body(MAIN, "void Navigate(int direction)", "void NavigateToBoundaryImage(bool last)")
assert "const BrowseContentKind targetKind = BrowseContentKind::Image2D;" in navigate
assert "BrowseContentKindForPath(files_[target]) == targetKind" in navigate
assert "currentIndex_ = target;" in navigate and "LoadCurrent(true);" in navigate

# A Browse2D completion commits only after the current generation/path and Host
# authority checks. The committed child surface, not an old retained raster,
# becomes the displayed source identity used by title and source metadata.
completion = body(MAIN, "void HandleAdvancedPreviewCompletion(", "void LoadCurrent(bool deferRawNavigation = false)")
assert "completion->generation != generation" in completion
assert "SamePath(completion->path, path)" in completion
assert "advancedPreviewHost_.CompletionStillCurrent" in completion
browse_start = completion.index("CompletionKind::Browse2D")
browse_end = completion.index("CompletionKind::Advanced", browse_start)
browse = completion[browse_start:browse_end]
assert "if (!success || !applied)" in browse
for token in (
    "const FileIdentityRecord identity = CachedFolderIdentity(path);",
    "displayedSourceIdentity_ = identity;",
    "displayedSourceIdentityPath_ = path;",
    "RefreshCurrentImageFileInfo(&identity);",
    'BeginImagePresentationEpoch(L"advanced-preview-browse2d");',
    "UpdateTitle();",
):
    assert token in browse, token
assert browse.index("displayedSourceIdentityPath_ = path;") < browse.index("UpdateTitle();")
assert "currentImageMatchesSource_ = true" not in browse

# Navigation intentionally retains a previous complete raster only as
# presentation fallback; it must remain non-editable until its own source commits.
load = body(MAIN, "void LoadCurrent(bool deferRawNavigation = false)", "void DispatchPendingRawNavigation()")
assert "currentImageMatchesSource_ = false;" in load
assert "keep the previous complete presentation and its identity" in load.lower()

print("PASS: deferred 2D browse identity hand-off contract")
