#!/usr/bin/env python3
from pathlib import Path
import sys
ROOT = Path(__file__).resolve().parents[1]
main = (ROOT / 'src/main.cpp').read_text(encoding='utf-8')
runtime = (ROOT / 'src/compare_session_runtime.h').read_text(encoding='utf-8')

def block(text,start,end):
    a=text.find(start); b=text.find(end,a+len(start)) if a>=0 else -1
    return '' if a<0 else (text[a:] if b<0 else text[a:b])

fail=[]
commit=block(runtime,'void CommitLoadedPane(','void CommitPaneFilePreview(')
if 'if(!syncOperations_) ResetPaneView(index);' not in commit:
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
if fail:
    for f in fail: print('FAIL:',f)
    sys.exit(1)
print('PASS: compare replacement/sync preserves each pane actual-size zoom while syncing normalized pan')
