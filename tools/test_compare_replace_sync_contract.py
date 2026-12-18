#!/usr/bin/env python3
from pathlib import Path
import sys

from viewer_app_source import read_viewer_app_main_body
ROOT = Path(__file__).resolve().parents[1]
main = read_viewer_app_main_body(ROOT)
runtime = (ROOT / 'src/compare_session_runtime.h').read_text(encoding='utf-8')

def block(text,start,end):
    a=text.find(start); b=text.find(end,a+len(start)) if a>=0 else -1
    return '' if a<0 else (text[a:] if b<0 else text[a:b])

fail=[]
commit=block(runtime,'void CommitLoadedPane(','void CommitPaneFilePreview(')
if 'if(!syncOperations_ && layout_!=CompareLayout::SingleFlip) ResetPaneView(index);' not in commit:
    fail.append('replacement Fit reset is not guarded by sync-off')
pan=block(runtime,'void ApplyPan(','void ApplyZoom(')
if 'centerU_[index]=centerU_[sourceIndex]' not in pan or 'centerV_[index]=centerV_[sourceIndex]' not in pan:
    fail.append('normalized pan is not propagated')
if 'zoomFactor_[index]=' in pan:
    fail.append('pan sync overwrites peer zoom/actual-size factor')
zoom=block(runtime,'void ApplyZoom(','void ApplyFitActualView(')
if 'zoomFactor_[index]*multiplicativeFactor' not in zoom:
    fail.append('zoom sync is not relative to each pane own zoom')
for token in ('centerU_[index]=centerU_[sourceIndex]','centerV_[index]=centerV_[sourceIndex]'):
    if token not in zoom: fail.append(f'zoom sync misses normalized center: {token}')
# Viewer must actually route mouse pan/wheel through those behavior methods.
if 'compareSession_.ApplyPan(' not in main: fail.append('ViewerApp no longer routes compare pan through session behavior')
if 'compareSession_.ApplyZoom(' not in main: fail.append('ViewerApp no longer routes compare zoom through session behavior')

wheel_helper = block(main, 'bool ApplyCompareWheelToPane(', 'void ZoomCompare(')
wheel = block(main, 'void ZoomCompare(', 'void BeginCompressionCompareTransition(')
replay = block(main, 'void ReplayPendingCompareWheelEvents(', 'void BeginCompressionCompareTransition(')
ready = block(main, 'void HandleCompareImageReady(', 'void QueueComparePaneUpgrade(')
pending_capture = block(runtime, 'bool HasCurrentPendingReplacementLoad(', 'std::optional<ComparePendingLoad> TakePendingLoad(')
pending_take = block(runtime, 'std::vector<ComparePendingWheelEvent> TakePendingLoadWheelEvents(', 'void ClearPendingLoadWheelGesture(')
fit_actual = block(runtime, 'void ApplyFitActualView(', '// Load/upgrade generations are readable')
if 'HasCurrentPendingReplacementLoad(index, loadGeneration)' not in wheel or \
   'RecordPendingLoadWheelEvent(index, loadGeneration' not in wheel:
    fail.append('pre-commit wheel input is not bound to the current pane load generation')
if 'PendingLoadSourceMatches(roleIndex,source)' not in pending_take or \
   'pendingWheelGeneration_[roleIndex]==generation' not in pending_capture:
    fail.append('pending wheel event consumption is not bound to current source and generation')
if 'TakePendingLoadWheelEvents(' not in ready or \
   ready.find('TakePendingLoadWheelEvents(') > ready.find('ClearPendingLoad(roleIndex)'):
    fail.append('accepted load does not consume its wheel intent before clearing the pending source')
if 'CommitLoadedPane(' not in ready or \
   ready.find('ReplayPendingCompareWheelEvents(') < ready.find('CommitLoadedPane('):
    fail.append('pending wheel input is not replayed after successful pane commit')
if 'syncAtCommit && event.targetHadImage' not in replay or \
   'ApplyCompareWheelToPane(pane, pointX, pointY, event.wheelDelta, false)' not in replay:
    fail.append('wheel replay can double-apply synchronized input to peers')
if 'if (syncPeers)' not in wheel_helper or 'compareSession_.SetPaneView(index, zoom, centerU, centerV)' not in wheel_helper:
    fail.append('wheel transform calculation is not shared with role-local replay')
if 'ClearPendingLoadWheelEvents(index);' not in fit_actual:
    fail.append('explicit Fit/Actual does not clear retained pre-commit wheel input')
if 'kMaximumPendingWheelEvents=256u' not in runtime or 'events.erase(events.begin())' not in runtime:
    fail.append('pending wheel history is not bounded')
if fail:
    for f in fail: print('FAIL:',f)
    sys.exit(1)
print('PASS: compare replacement/sync preserves each pane actual-size zoom while syncing normalized pan')
