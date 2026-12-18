from pathlib import Path

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
SETTINGS = (ROOT / 'src' / 'settings.cpp').read_text(encoding='utf-8')


def section(start: str, end: str) -> str:
    a = MAIN.index(start)
    b = MAIN.index(end, a)
    return MAIN[a:b]


availability = section('void RefreshSequenceAvailability()', 'void InvalidateRetainedSequenceCacheIfUnrelated')
assert 'currentImage_->IsAnimated()' in availability
assert 'animationSrgbFrames.size() > 1u' in availability
assert 'sequenceSession_.SetAvailability(' in availability
assert 'sequenceSession_.CandidateAvailable(' in availability

detect = section('bool DetectSequenceForCurrent()', 'void ReadSequenceFrame')
for token in (
    'BuildAnimationTimeline',
    'animationDelaysMs',
    'sequenceSession_.ConfigureEmbeddedAnimation(',
    'sequenceSession_.CommitNumberedSequence(',
    'sequenceSession_.SetGpuBudgetBytes(0u)',
):
    assert token in detect, f'missing session-owned animation/sequence setup: {token}'

activate = section('void SetSequencePreviewEnabled(bool enabled)', 'void SyncCurrentIndexToPath')
assert 'SequenceUsesEmbeddedAnimation()' in activate
assert 'StopGifAnimation()' in activate
assert 'TryShowSequenceFrame(sequenceSession_.Cursor(), false)' in activate
assert 'StartSequenceTimer()' in activate
assert 'ResetEmbeddedAnimationSequenceState()' in activate

show = section('bool TryShowSequenceFrame(size_t index, bool directLoad = false)', 'void StepSequence')
assert 'SequenceUsesEmbeddedAnimation()' in show
assert 'currentAnimationFrame_ = index' in show
assert 'bitmap_->CopyFromMemory' in show
assert 'QueuePriorityPrefetch' in show  # static sequence path still retained after branch

advance = section('void AdvanceSequenceFrame()', 'void SeekSequenceFromTimeline')
assert 'ResolveAnimationClockTarget' in advance
assert 'sequenceSession_.AnimationClockOffsetMs()' in advance
assert 'settings_.sequenceAutoLoop' in advance

fps = section('void ReadSequenceFps(bool normalizeText)', 'UINT SequenceIntervalMs() const')
assert 'SequenceUsesEmbeddedAnimation()' in fps
assert 'L"原速"' in fps

state = section('void UpdateToolbarState()', 'void UpdateSequencePositionControls')
assert 'sourceTimedAnimation' in state
assert 'L"原速"' in state
assert 'L"帧时"' in state

marker_cache = section('void EnsureSequenceSecondMarkerCache()', 'void DrawSequenceTimeline()')
assert 'sequenceSession_.AnimationTimelineState().cycleMs' in marker_cache
assert 'ResolveAnimationClockTarget' in marker_cache
ruler = section('void DrawSequenceTimeline()', 'void DrawCropOverlay')
assert 'sequenceSession_.SecondMarkerIndices()' in ruler

for fn in ('void QueueSequencePrefetch(size_t cursor)', 'void QueuePriorityPrefetch(const std::wstring& path)'):
    body = section(fn, '\n    void ' if fn.startswith('void QueueSequencePrefetch') else '\n    void DisplaySequenceImage')
    assert 'SequenceUsesEmbeddedAnimation()' in body

assert 'GIF 默认在普通浏览模式' in SETTINGS
assert '也可手动进入序列帧模式' in SETTINGS
assert ('帧时间' in SETTINGS or '原始帧时' in SETTINGS)

initial_view = section('void ApplyConfiguredInitialView()', 'void ResetViewForNewImage')
animation_default = initial_view.split('if (CurrentSourceUsesEmbeddedAnimation())', 1)[1].split(
    'if (!currentImage_ || settings_.autoFit)', 1)[0]
assert 'fitMode_ = false;' in animation_default
assert 'sourceWidth' in animation_default and 'currentImage_->width' in animation_default
assert 'RestoreGifViewState' not in initial_view
# Static auto-fit and large-image behavior remain on their existing path.
assert 'settings_.autoFit' in initial_view
assert 'fitMode_ = currentImage_->width > width || currentImage_->height > height;' in initial_view

commit = section('void CommitNormalForegroundImage(', 'void DisplayLoadedImage(')
display = section('void DisplayLoadedImage(', 'void QueueCurrentDecode(')
assert 'SetSequencePreviewEnabled(true)' not in display
assert 'CommitNormalForegroundImage(' in display
assert 'StartGifAnimation();' in commit

print('PASS: animated image sequence-mode contract')
