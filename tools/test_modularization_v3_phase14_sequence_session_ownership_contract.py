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

# Sequence business/session state must not be exposed as mutable references.
mutable_accessors=(
    'Available','UsesEmbeddedAnimation','AnimatedSource','AnimationTimelineState','AnimationClockOffsetMs',
    'AllFramesResident','GpuReadyCount','GpuBudgetBytes','FrameLoadPending','Frames','FrameNumbers',
    'Prefix','Suffix','MinimumDigits','MaximumDigits','Cursor','Fps','CandidateFlags','SecondMarkerIndices',
    'SecondMarkerSource','SecondMarkerFrameCount','SecondMarkerFps','SecondMarkerEmbedded')
for name in mutable_accessors:
    pattern=rf'^\s*[^\n;]*&\s*{name}\(\)\s*noexcept\s*\{{'
    need(re.search(pattern,SEQ,re.MULTILINE) is None,
         f'Sequence core state is still exposed mutably: {name}')

# Core compound behaviors introduced by Phase 14 must remain owned by the session.
for token in (
    'ResetEmbeddedAnimationState()', 'ClearFrameCatalog(', 'ResetForNewSource(',
    'ConfigureEmbeddedAnimation(', 'CommitNumberedSequence(', 'SetCandidateFlags(',
    'ResetCandidateFlags(', 'CandidateAvailable(', 'SetGpuResidency(', 'RemoveGpuReadyFrames(',
    'CommitDisplayedFrame(', 'BeginDirectFrameLoad(', 'SetFps(', 'ResetSecondMarkerCache(',
    'SecondMarkerCacheMatches(', 'AddSecondMarkerIndex('):
    need(token in SEQ, f'Sequence behavior API missing: {token}')

# ViewerApp may read Sequence state and own Win32 controls/timers, but must not mutate
# the business/session state through accessor lvalues or container mutation.
core_accessors=(
    'Available','UsesEmbeddedAnimation','AnimatedSource','AnimationTimelineState','AnimationClockOffsetMs',
    'AllFramesResident','GpuReadyCount','GpuBudgetBytes','FrameLoadPending','Frames','FrameNumbers',
    'Prefix','Suffix','MinimumDigits','MaximumDigits','Cursor','Fps','CandidateFlags','SecondMarkerIndices')
for field in core_accessors:
    base=rf'sequenceSession_\.{field}\(\)'
    mut=rf'{base}(?:\s*\[[^\]\n]+\])?\s*(?:=(?!=)|\+\+|--|\+=|-=|\.clear\(|\.reset\(|\.push_back\(|\.assign\(|\.fill\()'
    need(re.search(mut,MAIN) is None,
         f'ViewerApp still mutates Sequence core state directly: {field}')

for token in (
    'sequenceSession_.ConfigureEmbeddedAnimation(', 'sequenceSession_.CommitNumberedSequence(',
    'sequenceSession_.SetCandidateFlags(', 'sequenceSession_.RemoveGpuReadyFrames(',
    'sequenceSession_.CommitDisplayedFrame(', 'sequenceSession_.BeginDirectFrameLoad(',
    'sequenceSession_.ResetSecondMarkerCache('):
    need(token in MAIN, f'ViewerApp is not routed through Sequence behavior API: {token}')

# Win32 scheduling is intentionally not moved into the session runtime.
need('StartSequenceTimer()' in MAIN and 'StopSequenceTimer()' in MAIN,
     'Win32 Sequence timer ownership was unexpectedly moved/lost')
need('QiewerModularizationV3Phase14SequenceSessionOwnershipContract' in CMAKE,
     'Phase14 Sequence ownership contract not registered')

if fail:
    print('MODULARIZATION V3 PHASE14 SEQUENCE SESSION OWNERSHIP CONTRACT FAILED')
    for x in fail: print('-',x)
    sys.exit(1)
print('PASS: Sequence detection/frame/GPU/session state is owned by SequenceSessionRuntime')
