#!/usr/bin/env python3
from pathlib import Path
import re, sys
ROOT=Path(__file__).resolve().parents[1]
MAIN=(ROOT/'src/main.cpp').read_text(encoding='utf-8')
SEQ=(ROOT/'src/sequence_session_runtime.h').read_text(encoding='utf-8')
CMAKE=(ROOT/'CMakeLists.txt').read_text(encoding='utf-8')
fail=[]
def need(c,m):
    if not c: fail.append(m)

# Core playback state must be behavior-owned, not exposed as mutable references.
for token in (
    'bool& Playing()', 'bool& PlaybackRequested()', 'bool& Buffering()',
    'bool& FpsRetargetPending()', 'bool& ResumeAfterFpsRetarget()',
    'bool& StartedOnce()', 'bool& Scrubbing()', 'SequenceRuntimeState& RuntimeState()'):
    need(token not in SEQ, f'core Sequence state is still exposed mutably: {token}')
for token in (
    'RequestPlaybackWarmup()', 'StartBufferedPlayback(', 'StopPlayback()',
    'MarkPlaybackHealthy()', 'BeginFpsRetarget()', 'ApplyFpsRetargetDecision(',
    'BeginScrub(', 'EndScrub()', 'ReconcilePlayback(', 'UpdateBufferUi('):
    need(token in SEQ, f'Sequence behavior API missing: {token}')

need('sequenceSession_.RuntimeState()' not in MAIN, 'ViewerApp still reaches into SequenceRuntimeState directly')
for field in ('PlaybackRequested','Playing','Buffering','FpsRetargetPending','ResumeAfterFpsRetarget','StartedOnce','Scrubbing'):
    need(re.search(r'sequenceSession_\.'+field+r'\(\)\s*=', MAIN) is None,
         f'ViewerApp still writes Sequence core state directly: {field}')
for token in (
    'sequenceSession_.RequestPlaybackWarmup()', 'sequenceSession_.StartBufferedPlayback',
    'sequenceSession_.StopPlayback()', 'sequenceSession_.ReconcilePlayback(',
    'sequenceSession_.UpdateBufferUi(', 'sequenceSession_.BeginFpsRetarget()',
    'sequenceSession_.BeginScrub(x)', 'sequenceSession_.EndScrub()'):
    need(token in MAIN, f'ViewerApp is not routed through Sequence behavior API: {token}')

# Compile-shape regressions found during the phase must stay fixed.
step_start=MAIN.find('void StepSequence(int direction)')
step_end=MAIN.find('void AdvanceSequenceFrame()', step_start)
step=MAIN[step_start:step_end] if step_start>=0 and step_end>step_start else ''
need('size_t target = sequenceSession_.Cursor();' in step, 'StepSequence target is not declared locally')
buffer_start=MAIN.find('void UpdateSequenceBufferUiState()')
buffer_end=MAIN.find('bool IsProtectedGpuSequencePath', buffer_start)
buffer=MAIN[buffer_start:buffer_end] if buffer_start>=0 and buffer_end>buffer_start else ''
need('ResolveSequenceBufferUiState(' not in buffer, 'ViewerApp still resolves buffer UI state directly')
need('sequenceSession_.UpdateBufferUi(' in buffer, 'buffer UI state is not applied by SequenceSessionRuntime')

need('QiewerModularizationV3Phase10SequenceBehaviorContract' in CMAKE, 'Phase10 contract not registered')
if fail:
    print('MODULARIZATION V3 PHASE10 SEQUENCE BEHAVIOR CONTRACT FAILED')
    for x in fail: print('-',x)
    sys.exit(1)
print('PASS: Sequence playback/buffering/scrub/FPS behavior is owned by SequenceSessionRuntime')
