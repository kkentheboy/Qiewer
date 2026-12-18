from pathlib import Path

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
SETTINGS = (ROOT / 'src' / 'settings.cpp').read_text(encoding='utf-8')
CACHE_RUNTIME = (ROOT / 'src' / 'image_cache_runtime.h').read_text(encoding='utf-8')


def require(token: str, reason: str) -> None:
    if token not in MAIN:
        raise AssertionError(f'{reason}: missing {token!r}')


def ordered(*tokens: str) -> None:
    pos = -1
    for token in tokens:
        nxt = MAIN.find(token, pos + 1)
        if nxt < 0:
            raise AssertionError(f'missing ordered token {token!r}')
        pos = nxt


require('RightMouseGestureCandidate::EnterCompare', 'right-drag compare candidate must exist')
require('width * 0.32', 'compare gesture must use the 20%-shorter 32% viewport-width commit threshold')
require('SetEdgeComparePreviewZone(active ? EdgeCompareDropZone::Right : EdgeCompareDropZone::None)',
        'a rightward gesture must use the right-edge preview so its non-incoming original is on the left')
require('if (dx <= deadZone) return false;', 'compare gesture must reject leftward drags')
require('x - temporaryGroupRightStart_.x >= threshold;', 'compare gesture threshold must measure rightward travel')
require('const D2D1_RECT_F sourceRect = EdgeComparePreviewDestination();',
        'commit must continue from the current preview position without jumping')
require('EnterEmptyCompareFromGesture(sourceRect);', 'successful gesture must enter an empty compare session')
require('workspaceMode_ == WorkspaceMode::Normal && RightCompareGestureDirectionMatches(x, y)',
        'gesture must be limited to single-image normal browsing')
ordered('!ExtractClosedGestureLoop(temporaryGroupGestureTrail_).empty()',
        'workspaceMode_ == WorkspaceMode::Normal && RightCompareGestureDirectionMatches(x, y)')

require('struct CompareEmptyPickerLayout', 'empty compare pane must have an adaptive thumbnail layout')
require('const std::size_t totalItems = candidateCount;', 'thumbnail grids must contain only actual image candidates')
if 'DrawThumbnailCardLabel(cell, L"添加文件"' in MAIN:
    raise AssertionError('thumbnail browser must not reintroduce the add-file tile')
require('CompareEmptyPickerCandidateIndices(int pane)', 'picker must source and rank candidates for the active compare pane')
require('result.push_back(i);', 'folder items must populate the picker')
require('ThumbnailBitmapForPath(path)', 'picker must reuse the nonblocking thumbnail cache')
require('HandleCompareEmptyPickerWheel', 'empty-pane thumbnail grid must scroll when it overflows')
require('StartCompareLoad(selectedPath, pane, CompareLoadReason::Thumbnail);',
        'clicking an image thumbnail from the browsed directory must load it directly into the empty pane')
require('for (auto& state : compareThumbnailBrowserStates_) state.prefetchPending = true;',
        'resize/layout changes must allow newly visible picker thumbnails to prefetch')
require('EnqueuePrefetchCandidates(paths, false, kThumbnailPreviewEdge, false, true);',
        'visible empty-pane thumbnails must append to shared work and use burst raster lanes without clearing sibling grids')
if 'bool parallelThumbnail = false;' not in CACHE_RUNTIME:
    raise AssertionError('prefetch requests must distinguish foreground thumbnail bursts from ordinary browsing')
require('item.parallelThumbnail',
        'auxiliary raster workers must accept explicitly foreground thumbnail requests')
require('if (ComparePaneIsEmptyReplaceable(pane)) InvalidateComparePane(pane);',
        'thumbnail completion/GPU promotion must repaint the empty compare picker immediately')

# The new gesture/session setup must not reintroduce synchronous disk stat on the UI thread.
start = MAIN.index('bool EnterEmptyCompareFromGesture(')
end = MAIN.index('void CommitEdgeCompareDrop(', start)
segment = MAIN[start:end]
if 'QueryFileIdentity(' in segment or 'GetFileAttributes' in segment:
    raise AssertionError('gesture compare entry must not synchronously stat the source file on the UI thread')
if 'StartCompareEnterVisualAnimation(sourceRect);' not in segment:
    raise AssertionError('gesture compare entry must animate from the already-leftward preview rectangle')

# The release path captures the visual rectangle before it disables the edge
# preview.  Reversing that order makes the image rebound toward the normal
# centered/right position for one frame before entering its left compare pane.
release_start = MAIN.index('if (candidate == RightMouseGestureCandidate::EnterCompare')
release_end = MAIN.index('if (candidate == RightMouseGestureCandidate::CompareFill', release_start)
release = MAIN[release_start:release_end]
capture = release.index('const D2D1_RECT_F sourceRect = EdgeComparePreviewDestination();')
stop = release.index('StopEdgeComparePreviewAnimation();')
enter = release.index('EnterEmptyCompareFromGesture(sourceRect);')
if not capture < stop < enter:
    raise AssertionError('gesture commit must preserve the leftward preview rect through compare entry')

preview_start = MAIN.index('void SetRightCompareGesturePreview(bool active)')
preview_end = MAIN.index('void UpdateRightMouseGestureDecision', preview_start)
preview = MAIN[preview_start:preview_end]
if 'EdgeCompareDropZone::Left' in preview:
    raise AssertionError('rightward gesture preview must not place the original in the right half')

if '向右拖动' not in SETTINGS or '视口宽度 32%' not in SETTINGS or '空分栏会直接显示' not in SETTINGS:
    raise AssertionError('help must document the hidden right-drag gesture and empty-pane thumbnail picker')

print('PASS: compare gesture + empty pane picker contract')
