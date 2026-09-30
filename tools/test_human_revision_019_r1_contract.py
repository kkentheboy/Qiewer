#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8-sig", errors="replace")


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def block(text, start, end):
    i = text.find(start)
    if i < 0:
        return ""
    j = text.find(end, i + len(start))
    return text[i:] if j < 0 else text[i:j]

# 019-R1-01: pending search feedback visibly moves using a dedicated orange band,
# tied to the existing UI feedback ticker instead of creating another timer owner.
status = block(MAIN, "void DrawThumbnailRecursiveSearchStatus(", "void ClearThumbnailSearchQuery()")
for token in (
    "kThumbnailRecursiveSearchBandPeriodMs = 920u",
    "normalThumbnailRecursiveSearchStartedAt_",
    "D2D1::ColorF(1.0f, 0.36f, 0.0f, 1.0f)",
    "std::fmod",
):
    require(token in MAIN or token in status, f"recursive search moving orange band missing: {token}")
needs_ticks = block(MAIN, "bool UiFeedbackNeedsTicks() const", "bool UiFeedbackNeedsHighRefresh() const noexcept")
require("normalThumbnailRecursiveSearchPending_" in needs_ticks,
        "recursive search animation must reuse the shared UI feedback ticker")

# 019-R1-02: recursive results are streamed in bounded batches rather than appearing
# only once after the entire recursive traversal finishes.
for token in (
    "kMessageThumbnailRecursiveSearchBatchReady = WM_APP + 76",
    "struct ThumbnailRecursiveSearchBatchAsyncResult",
    "kThumbnailRecursiveSearchBatchSize = 32u",
    "kThumbnailRecursiveSearchBatchLatencyMs = 100u",
    "publishRecursiveBatch(false);",
    "publishRecursiveBatch(true);",
    "HandleThumbnailRecursiveSearchBatch",
):
    require(token in MAIN, f"progressive recursive search delivery missing: {token}")

worker = block(MAIN, "void StartFolderScanWorker()", "void RequestFolderScanWorkerStop()")
require("folderBrowse_.DeliverScanIfCurrent(request.ticket" in worker and
        "kMessageThumbnailRecursiveSearchBatchReady" in worker,
        "progressive batches must use the existing folder-scan async authority")

# 019-R1-03: current-folder matches remain visible as the first stage, and deeper
# batches merge/dedupe into the same result set without resetting scroll each batch.
queue = block(MAIN, "void QueueThumbnailRecursiveSearch()", "bool NavigateThumbnailBrowserHistory")
for token in (
    "const std::vector<std::size_t> currentMatches = NormalThumbnailBrowserCandidateIndices();",
    "normalThumbnailRecursiveSearchFiles_ = std::move(seed);",
    "normalThumbnailRecursiveSearchSeen_",
    "normalThumbnailRecursiveSearchActive_ = true;",
    "normalThumbnailRecursiveSearchPending_ = true;",
):
    require(token in queue, f"recursive search first-stage seed missing: {token}")

handler = block(MAIN, "void HandleThumbnailRecursiveSearchBatch(", "void HandleFolderScanReady(")
require("normalThumbnailRecursiveSearchSeen_.insert" in handler and
        "normalThumbnailRecursiveSearchFiles_.push_back(path);" in handler,
        "streamed batches must dedupe and merge into the live search result set")
require("normalThumbnailBrowserState_.scrollRow = 0" not in handler,
        "streamed batch arrival must not jump the thumbnail grid back to row zero")

# 019-R1-04: terminal completion merges any last batch/final list instead of replacing
# the live streamed result vector with one final bulk swap.
ready = block(MAIN, "void HandleFolderScanReady(", "void HandleFolderNavigationReady(")
# HandleFolderNavigationReady appears earlier in source in some revisions; fallback broader region.
if not ready:
    ready = MAIN[MAIN.find("void HandleFolderScanReady("):]
require("normalThumbnailRecursiveSearchSeen_.insert" in ready,
        "final recursive result must merge through the same dedupe authority")
require("normalThumbnailRecursiveSearchFiles_ = std::move(result->snapshot.files)" not in ready,
        "final recursive result must not replace the entire streamed list in one bulk commit")

# Existing 019 semantics remain: 1 second debounce + short-lived memory cache.
require("kThumbnailSearchDebounceMs = 1000u" in MAIN, "019 1-second search debounce regressed")
for token in (
    "kThumbnailRecursiveSearchCacheMaxRoots = 3u",
    "kThumbnailRecursiveSearchCacheMaxBytes = 32u * 1024u * 1024u",
    "kThumbnailRecursiveSearchCacheTtlMs = 10u * 60u * 1000u",
):
    require(token in MAIN, f"019 recursive cache regressed: {token}")

print("PASS: Human Revision 019-R1 progressive search feedback contract")
