from pathlib import Path
import sys

root = Path(__file__).resolve().parents[1]
main = (root / 'src' / 'main.cpp').read_text(encoding='utf-8')
failures = []

def need(ok, msg):
    if not ok:
        failures.append(msg)

# Visible foreground loads own their own generation. An in-flight speculative
# prefetch must never be promoted into the foreground owner.
for forbidden in (
    'PromotePrefetchForForeground',
    'IsPromotedPrefetchTarget',
    'promotedPrefetchPath_',
    'promotedPrefetchGeneration_',
):
    need(forbidden not in main, f'obsolete prefetch-promotion state still present: {forbidden}')
need('void CancelSpeculativePrefetch()' in main, 'prefetch cancellation is not single-owner')
need('request.epoch == imageCache_.CurrentPrefetchEpoch()' in main,
     'prefetch commit is not bound to the current epoch')
need('const auto cancelled = [this, ticket = request.ticket, epoch = request.epoch]()' in main and
     'ticket.cancellation.IsCancelled()' in main,
     'prefetch decoder cancellation is not bound to its gate ticket and epoch')

# A foreground result must pass both generation and current-path identity before
# it can commit pixels. This prevents a late PSD/RAW/JPEG result from replacing a
# newer file selected by rapid navigation.
need('result->generation == currentGeneration' in main and
     'SamePath(result->path, files_[currentIndex_])' in main,
     'foreground result lacks generation+path commit guard')

# A previous frame may remain displayed while a cross-file A->B presentation is
# uploaded. Identity mismatch may reject only same-path replacement; applying it
# across different paths would falsely cancel the valid B presentation.
pending_start = main.find('bool IsCurrentPendingForeground() const')
pending_end = main.find('bool ShouldUseCooperativePresentation(', pending_start)
if pending_start < 0 or pending_end < 0:
    failures.append('IsCurrentPendingForeground missing')
else:
    pending = main[pending_start:pending_end]
    need('SamePath(pendingForeground_.path, displayedSourceIdentityPath_)' in pending,
         'pending presentation identity guard is not scoped to the displayed source path')
    need('!SameFileIdentity(pendingForeground_.identity, displayedSourceIdentity_)' in pending,
         'same-path pending presentation does not reject a changed stable identity')
    need(pending.find('SamePath(pendingForeground_.path, displayedSourceIdentityPath_)') <
         pending.find('!SameFileIdentity(pendingForeground_.identity, displayedSourceIdentity_)'),
         'identity mismatch guard is evaluated before its same-path scope')

# If the UI message cannot be posted while the window is still alive, the current
# load must not leave the global loading state latched forever.
need((('if (!stopping && request.generation == imageLoad_.Generation().load())' in main and
      'imageLoad_.ForegroundActive().store(false);' in main) or
     ('kMessageAsyncLoadTerminal' in main and 'HandleAsyncLoadTerminal' in main and
      'SignalUiTerminalMessage' in main)),
     'foreground PostMessage failure can leave loading latched')

# Worker cancellation callbacks may read atomics only. UI-only workspace mode is
# verified by the message handler instead of being read cross-thread.
needle = 'const auto cancelled = [this, generation, index, ticket]() {'
pos = main.find(needle)
need(pos >= 0, 'compare detail cancellation callback missing')
if pos >= 0:
    block = main[pos:pos + 700]
    need('IsCompareVisualMode()' not in block,
         'compare detail worker reads non-atomic workspace mode cross-thread')
    need('compareSession_.IsUpgradeGenerationCurrent(index, generation)' in block,
         'compare detail worker is not generation-cancelled')
    need('ticket.cancellation.IsCancelled()' in block,
         'compare detail worker is not gate-cancelled')

# The coalesced fast-navigation timer only queues the latest generation; it does
# not restart speculative cancellation/epoch churn after LoadCurrent already did it.
dispatch = main.find('void DispatchPendingRawNavigation()')
if dispatch >= 0:
    block = main[dispatch:dispatch + 2200]
    need('CancelPendingPrefetchForForeground();' not in block,
         'coalesced navigation dispatch churns prefetch epoch a second time')
    need('generation != imageLoad_.CurrentGeneration()' in block and
         'SamePath(path, files_[currentIndex_])' in block,
         'coalesced navigation dispatch lacks latest-target guard')
else:
    failures.append('DispatchPendingRawNavigation missing')

# Fast mode is timing/hysteresis based: a discrete key tap must not retire the
# feedback lane before the settle timer requests the exact final target.
release_start = main.find('void EndBrowseKeyHold(WPARAM key)')
release_end = main.find('void HandleKeyUp(', release_start)
if release_start < 0 or release_end < 0:
    failures.append('EndBrowseKeyHold missing')
else:
    release = main[release_start:release_end]
    need('ArmBrowseSettleTimer(kBrowseSettleDelayMs);' in release,
         'key release does not preserve rapid mode until the hysteresis boundary')
    need('InvalidateFastBrowseFeedbackSession();' not in release,
         'key release prematurely cancels rapid feedback')

feedback_start = main.find('bool CommitFastBrowseFeedbackAtomic(')
feedback_end = main.find('void HandleAsyncImageReady(', feedback_start)
if feedback_start < 0 or feedback_end < 0:
    failures.append('CommitFastBrowseFeedbackAtomic missing')
else:
    feedback = main[feedback_start:feedback_end]
    need('result.generation != imageLoad_.CurrentGeneration()' in feedback and
         'SamePath(result.path, files_[currentIndex_])' in feedback,
         'rapid feedback can commit a stale or non-current target')

feedback_worker_start = main.find('void StartFastBrowseFeedbackWorker()')
feedback_worker_end = main.find('bool EnsureFastBrowseFeedbackWorkerStarted()', feedback_worker_start)
if feedback_worker_start < 0 or feedback_worker_end < 0:
    failures.append('fast browse feedback worker missing')
else:
    feedback_worker = main[feedback_worker_start:feedback_worker_end]
    need('DecodeExplorerCachedThumbnail(' in feedback_worker and
         'result->decodeSource = L"explorer-cache-only"' in feedback_worker,
         'rapid feedback does not reuse the cache-only Explorer thumbnail lane')
    need('const bool transientHeavy = IsPsdExtension(request.path)' in feedback_worker and
         'if (!result->image && !transientHeavy && !cancelled())' in feedback_worker,
         'rapid PSD/PSB or DeferredPreview2D feedback can fall through to generic DecodePath')

deferred_start = main.find('previewRoute.route == qiewer::integration::BrowseRoute::DeferredPreview2D')
deferred_end = main.find('FileIdentityRecord cachedIdentity{};', deferred_start)
if deferred_start < 0 or deferred_end < 0:
    failures.append('DeferredPreview2D browse path missing')
else:
    deferred = main[deferred_start:deferred_end]
    need('if (navigationState_.fast)' in deferred and
         'const bool feedbackQueued = QueueFastBrowseFeedback(path, generation);' in deferred and
         deferred.find('QueueFastBrowseFeedback(path, generation)') <
         deferred.find('imageLoad_.SetForegroundActive(false);') <
         deferred.find('return;'),
         'rapid DeferredPreview2D feedback-only path does not release foreground ownership before return')

load_start = main.find('void LoadCurrent(bool deferRawNavigation = false)')
load_end = main.find('void DispatchPendingRawNavigation()', load_start)
if load_start < 0 or load_end < 0:
    failures.append('LoadCurrent fast-feedback branches missing')
else:
    load = main[load_start:load_end]
    ordinary_start = load.find('if (fastBrowsePreview && QueueFastBrowseFeedback(path, generation))')
    ordinary_end = load.find('const bool largeFile =', ordinary_start)
    if ordinary_start < 0 or ordinary_end < 0:
        failures.append('ordinary rapid-feedback branch missing')
    else:
        ordinary = load[ordinary_start:ordinary_end]
        need(ordinary.find('QueueFastBrowseFeedback(path, generation)') <
             ordinary.find('imageLoad_.SetForegroundActive(false);') <
             ordinary.find('return;'),
             'successful ordinary rapid feedback does not release foreground ownership before return')
        need('QueueCurrentDecode(' in load[ordinary_end:],
             'ordinary rapid-feedback miss no longer falls through to its foreground decoder')

prefetch_start = main.find('void QueueProactiveFolderPrefetch()')
prefetch_end = main.find('void QueueAdjacentPrefetch()', prefetch_start)
if prefetch_start < 0 or prefetch_end < 0:
    failures.append('proactive folder prefetch missing')
else:
    prefetch = main[prefetch_start:prefetch_end]
    need('if (navigationState_.fast && IsPsdExtension(candidate)) continue;' in prefetch,
         'rapid speculative PSD/PSB prefetch may enter generic DecodePath')

settle = main.find('if (wParam == kBrowseSettleTimerId)')
if settle < 0 or 'LoadCurrent(false);' not in main[settle:settle + 1300]:
    failures.append('settle boundary does not request the exact latest target')

if failures:
    print('ASYNC NAVIGATION CONTRACT FAILED')
    for failure in failures:
        print('-', failure)
    sys.exit(1)
print('ASYNC NAVIGATION CONTRACT PASS')
