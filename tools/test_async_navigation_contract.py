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

if failures:
    print('ASYNC NAVIGATION CONTRACT FAILED')
    for failure in failures:
        print('-', failure)
    sys.exit(1)
print('ASYNC NAVIGATION CONTRACT PASS')
