from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src' / 'main.cpp').read_text(encoding='utf-8')
TICKER = (ROOT / 'src' / 'playback_ticker.cpp').read_text(encoding='utf-8')
RUNTIME = (ROOT / 'src' / 'animation_runtime.cpp').read_text(encoding='utf-8')
APNG = (ROOT / 'src' / 'apng_runtime.cpp').read_text(encoding='utf-8')
ANIMATED_DECODE = (
    (ROOT / 'src' / 'animated_image_decode.h').read_text(encoding='utf-8') +
    (ROOT / 'src' / 'animated_image_decode.cpp').read_text(encoding='utf-8')
)
TEMP = (ROOT / 'src' / 'temporary_group.cpp').read_text(encoding='utf-8')
SETTINGS = (ROOT / 'src' / 'settings.cpp').read_text(encoding='utf-8')


def section(text: str, start: str, end: str) -> str:
    a = text.index(start)
    b = text.index(end, a)
    return text[a:b]

# Animated thumbnails/adjacent prefetch must be first-frame-only, while foreground
# receives a real full-animation upgrade.
decode_start = 'HRESULT DecodeImageFileLegacy(' if 'HRESULT DecodeImageFileLegacy(' in MAIN \
    else 'HRESULT DecodeImageFile('
decode = section(MAIN, decode_start, 'bool IsPointInsideRect')
assert 'AnimationDecodePolicy::FirstFrameOnly' in decode
assert 'AnimationDecodePolicy::Full' in decode
assert 'HasAnimatedPngControlChunk(path)' in decode
assert 'output->animationSource = true' in decode
assert 'output->displayProxy = true' in decode
assert 'RunAnimatedImageDecode' in decode
assert 'AnimatedImageDecodeMode::BackgroundPrefetch' in ANIMATED_DECODE
assert 'AnimatedImageDecodeMode::Foreground' in ANIMATED_DECODE

# Animation proxies are bounded by both memory and viewport edge.
assert 'maximumEdge' in RUNTIME
assert 'sourceEdge > maximumEdge' in RUNTIME
assert 'std::min(scale' in RUNTIME

# Playback must not repaint the whole window on every GIF/sequence frame.
gif = section(MAIN, 'void AdvanceGifFrame()', 'size_t MaximumCacheBytes() const')
assert 'InvalidateImageViewportOnly()' in gif
assert 'InvalidateRect(hwnd_, nullptr' not in gif
show_sequence = section(MAIN, 'void DisplaySequenceImage(', 'bool DisplayGpuOnlySequenceFrame')
assert 'InvalidateSequencePlaybackVisuals()' in show_sequence
assert 'InvalidateRect(hwnd_, nullptr' not in show_sequence
show_gpu = section(MAIN, 'bool DisplayGpuOnlySequenceFrame(', 'bool TryShowSequenceFrame')
assert 'InvalidateSequencePlaybackVisuals()' in show_gpu

# Frame-position controls and second ticks remain throttled/precomputed.
embedded_show = section(MAIN, 'bool TryShowSequenceFrame(size_t index, bool directLoad = false)', 'void StepSequence')
assert 'UpdateSequencePositionControls(directLoad)' in embedded_show
marker_cache = section(MAIN, 'void EnsureSequenceSecondMarkerCache()', 'void DrawSequenceTimeline()')
assert 'sequenceSession_.SecondMarkerCacheMatches(' in marker_cache
assert 'sequenceSession_.ResetSecondMarkerCache(' in marker_cache
assert 'sequenceSession_.AddSecondMarkerIndex(' in marker_cache
assert 'sequenceSession_.SecondMarkerIndices()' in section(MAIN, 'void DrawSequenceTimeline()', 'void DrawCropOverlay')

# CPU cache identity should reuse folder-scan fingerprints on hot paths.
assert 'std::shared_ptr<DecodedImage> GetCachedImage' in MAIN
assert 'FileIdentityRecord StoreCachedImage' in MAIN
assert MAIN.count('CachedFolderIdentity(path)') >= 3

# Thumbnail cache is byte-bounded and consolidated, with no old parallel identity/LRU maps.
assert 'struct ThumbnailImageCacheEntry' in MAIN
assert 'struct ThumbnailBitmapCacheEntry' in MAIN
for old in ('thumbnailImageIdentity_', 'thumbnailImageLastUse_',
            'thumbnailBitmapIdentity_', 'thumbnailBitmapLastUse_'):
    assert old not in MAIN
thumb_trim = section(MAIN, 'void TrimThumbnailImageCacheUnderSync(', 'void ClearThumbnailBitmaps()')
assert 'byteLimit' in thumb_trim
assert 'DecodedImageByteSize' in thumb_trim

# Persistent temporary-group fallback must be evicted from RAM once the official
# thumbnail is ready; crash leftovers are pruned at startup.
assert 'ReleaseTemporaryGroupFallbackMemory' in MAIN
assert 'CleanupTemporaryGroupThumbnailCacheArtifacts' in MAIN
assert '.write.' in TEMP and '.tmp.' in TEMP

# RAW failure caches are TTL + bounded rather than permanent unbounded maps.
# Transient preview failures use only a short anti-thrash backoff; only a
# classified stable-unsupported result may use the longer bounded TTL.
assert 'PruneRawFailureCachesLocked' in MAIN
assert 'kMaximumEntries = 256u' in MAIN
assert 'kTransientBackoffMs = 1500ull' in MAIN
assert 'kStableUnsupportedTtlMs = 10ull * 60ull * 1000ull' in MAIN
assert 'RawFailureTtlMs(it->second.kind)' in MAIN
assert 'kUnavailableTtlMs' in MAIN

# D2D target loss must stop animations carrying old target-owned bitmaps.
recreate = section(MAIN, 'if (hr == D2DERR_RECREATE_TARGET)', 'return hr;')
assert 'StopTemporaryGroupAnimation()' in recreate
assert 'ResetTemporaryGroupPointerState(false)' in recreate

# All high-resolution animation clients share one scheduler. The scheduler uses an
# auto-reset wake event, holds owner access under Remove()'s mutex, and generation
# tokens reject stale queued messages.
assert 'class PlaybackTickerScheduler' in TICKER
assert 'CreateEventW(nullptr, FALSE, FALSE, nullptr)' in TICKER
assert 'std::lock_guard<std::mutex> lock(mutex_)' in TICKER
assert 'static_cast<WPARAM>(entry.generation)' in TICKER
assert 'Acknowledge(std::uint64_t generation)' in TICKER
assert 'ResetEvent(wakeEvent_)' not in TICKER

# Minimized windows suspend real animation/sequence playback, not only decorative pulse.
wm_size = section(MAIN, 'case WM_SIZE:', 'case WM_MOVE:')
assert 'SIZE_MINIMIZED' in wm_size
assert 'StopGifAnimation(false)' in wm_size
assert 'StopSequenceTimer()' in wm_size
assert 'resumeGifAfterMinimize_' in wm_size
assert 'resumeSequenceAfterMinimize_' in wm_size

# EditWorkspace parameter wheel adjustments are session-local edits, not persisted legacy settings.
wheel = section(MAIN, 'void StepEditorParameter(HWND control, int direction)', 'void ResetEditorParameter(HWND control)')
assert 'SetEditorParameterValue' in wheel
assert 'Session().Checkpoint' in wheel
assert 'QueueSettingsSave()' not in wheel
assert 'SaveSettings' not in wheel

# Monitor-colour animation conversion is done once off the playback hot path.
# Full-animation decode is already memory-bounded, so all converted frames can be
# retained and a GIF/APNG never reconverts the same frame every loop.
current_frame = section(MAIN, 'const std::vector<BYTE>& CurrentFramePixels()', 'UINT UiAnimationTickMs() const')
assert 'currentImage_->animationSrgbFrames.size()' in current_frame
assert 'BuildAnimationDisplayFramesForMonitor' in MAIN
assert MAIN.count('BuildAnimationDisplayFramesForMonitor(') >= 4
assert 'animationDisplayCacheOwner_.lock()' in current_frame
assert 'std::weak_ptr<DecodedImage> animationDisplayCacheOwner_' in MAIN

# APNG is a first-class dynamic format and documented in Help.
assert 'DecodeAnimatedPngWithWic' in MAIN
assert 'ParseApngPayloads' in MAIN
assert 'acTL' in APNG and 'fcTL' in APNG and 'fdAT' in APNG
assert 'idatSlices' in APNG
assert 'APNG' in SETTINGS

print('PASS: fix-all cache/animation contract')
