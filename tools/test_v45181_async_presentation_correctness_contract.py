from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

def read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8-sig")

main = read("src/main.cpp")
image_load = read("src/image_load_runtime.h")
image_cache = read("src/image_cache_runtime.h")
split = read("src/split_ui.inc")
scan = read("src/file_scan.cpp")
format_policy = read("src/image_format_policy.cpp")
assoc = read("src/file_associations.cpp")
settings_h = read("src/settings.h")
settings_persistence = read("src/settings_persistence.cpp")
installer = read("installer/Qiewer_core.iss")
version = read("version.iss")
cmake = read("CMakeLists.txt")
manifest = read("resources/app.manifest")
resource = read("resources/app.rc")

# Version identity: every product modification increments the patch and all embedded
# version authorities remain synchronized.
assert '#define QiewerVersion "4.5.184"' in version
assert 'set(QIEWER_VERSION "4.5.184")' in cmake
assert 'version="4.5.184.0"' in manifest
assert 'FILEVERSION 4,5,184,0' in resource

# Rotation-only edits remain dirty edits; no safety gate may silently exempt them.
assert 'if (!dirty_ || HasOnlyRotationEdits()) return true;' not in main
assert 'dirty_ && !HasOnlyRotationEdits()' not in main
assert '(dirty_ && !HasOnlyRotationEdits())' not in main

# Split export is WYSIWYG: Confirm uses the session's exact geometry and does not
# silently resolve/move boundaries again after the user saw/edited the preview.
confirm = main  # include lives inside ViewerApp at compile time; inspect source directly below
split_confirm = split[split.index('void ConfirmSplitExport()'):split.index('void HandleSplitExportReady')]
assert 'splitSession_.PreviewRects()' in split_confirm
assert 'splitSession_.ExportRects(1)' in split_confirm
assert 'ResolveLongExportBoundaries' not in split_confirm
assert 'UnsafeSplitExportRectIndices(1)' in split_confirm
assert '请调整已标红的切片/切线后重试' in split_confirm
assert 'SplitExportGeometryValid(1)' in main
assert 'invalidRectFill' in split and 'invalidRectBrush' in split

# Foreground busy has exact decode and cooperative-presentation owners in addition
# to the legacy explicit scheduling fence.
for token in (
    'foregroundDecodeOwnerTicket_',
    'foregroundPresentationOwnerTicket_',
    'BeginForegroundDecode',
    'EndForegroundDecodeIfOwnerGeneration',
    'BeginForegroundPresentation',
    'EndForegroundPresentationIfOwner',
):
    assert token in image_load
assert 'imageLoad_.BeginForegroundDecode(request.ticket);' in main
assert 'imageLoad_.BeginForegroundPresentation(pendingForeground_.ticket);' in main

# Scalar terminal delivery carries and verifies exact ticket identity; generation-only
# terminal handling is forbidden because two foreground tickets can share an image generation.
assert 'HandleAsyncLoadTerminal(\n                    static_cast<std::uint64_t>(wParam),\n                    static_cast<std::uint64_t>(lParam));' in main
assert re.search(r'void HandleAsyncLoadTerminal\(\s*std::uint64_t generation,\s*std::uint64_t ticketGeneration\)', main)
assert 'foreground.generation != ticketGeneration' in main
assert '!imageLoad_.EndForegroundDecodeIfOwnerGeneration(ticketGeneration)' in main
assert 'static_cast<LPARAM>(request.ticket.generation)' in main

# A presentation identity change has an epoch. The first paint of a new epoch is
# forced to the full client even though the HWND render target retains contents.
assert 'BeginImagePresentationEpoch' in main
assert 'forceFullPresentationPaint_ = true;' in main
assert 'InvalidateRect(hwnd_, nullptr, FALSE);' in main
assert 'if (fullPresentationPaint) GetClientRect(hwnd_, &effectivePaint);' in main
assert 'fullyPaintedPresentationSerial_ = presentationSerial_;' in main
assert 'fullyPaintedPresentationSerial_ == firstDrawPresentationSerial_' in main
assert 'D2D1_PRESENT_OPTIONS_RETAIN_CONTENTS' in main

# Normal navigation keeps the old presentation identity while those old complete pixels
# intentionally remain visible; editing still requires exact logical/presented identity.
load_current = main[main.index('void LoadCurrent(bool deferRawNavigation'):]
load_current = load_current[:load_current.index('void Navigate') if 'void Navigate' in load_current else 9000]
assert 'currentImageMatchesSource_ = false;' in load_current
old_clear = 'displayedSourceIdentity_ = {};\n        displayedSourceIdentityPath_.clear();'
assert old_clear not in load_current[:3500]
assert 'const bool presentedSourceMatches' in main
assert 'SamePath(displayedSourceIdentityPath_, files_[currentIndex_])' in main
assert 'const std::wstring titlePath = currentImage_ && bitmap_ && !displayedSourceIdentityPath_.empty()' in main

# GIF same-session round-trip state is per path and bounded.
for token in ('GifViewState', 'CapturePresentedGifViewState()', 'RestoreGifViewState(CurrentSourcePath())',
              'while (gifViewStates_.size() > 64u)'):
    assert token in main

# Follow Explorer must not silently drop RAW companions or force mixed RAW folders to
# natural order simply because they contain RAW files.
follow = scan[scan.index('void SortImagePathsByMode'):]
assert 'const bool containsRaw' not in follow[:3500]
assert 'sortMode != BrowseSortMode::FollowExplorer && IsRaw(candidate)' in scan
assert 'settings_.browseSortMode == static_cast<int>(fasticc::BrowseSortMode::FollowExplorer)' in main
assert 'settings_.browseSortMode != static_cast<int>(fasticc::BrowseSortMode::FollowExplorer)' in main

# Visible thumbnail cache reads use the cache synchronization boundary, while exactly
# one designated prefetch worker can serve parallel visible thumbnails during foreground work.
visible = main[main.index('bool VisibleThumbnailPrefetchOutstanding'):main.index('bool ThumbnailPrefetchFailedForCurrentEpoch')]
assert 'std::lock_guard<std::mutex> lock(imageCache_.CacheMutex());' in visible
assert 'visibleThumbnailBypassWorker = workerIndex == 2u' in main
assert 'visibleThumbnailBypassWorker && item.parallelThumbnail' in main
assert '!foregroundBlocksItem(item)' in image_cache

# DDS/TGA are browser-supported, associated, persisted, and advertised by installer.
for ext in ('.dds', '.tga'):
    assert f'L"{ext}"' in assoc
    assert f'L"{ext}"' in format_policy
    assert f'Software\\Classes\\{ext}\\OpenWithProgids' in installer
    assert f"RegisterCapability('{ext}', ImageProgIdName);" in installer
assert 'std::array<std::wstring_view, 55> kAssociationExtensions' in assoc
assert '((std::uint64_t{1} << 55) - 1)' in settings_h
assert 'AllAssociationExtensionMask()' in settings_persistence

print('PASS: Qiewer 4.5.184 async ownership / presentation / persistence closure contract')
