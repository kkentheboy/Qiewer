#!/usr/bin/env python3
"""Contract test for EXR thumbnail badge removal, provider version bump, and 2D open mode."""

from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
RASTER = (ROOT / 'tools/cmyk_thumbnail_fix/QiewerCmykThumbnail.cpp').read_text(encoding='utf-8')
VERSIONS = (ROOT / 'src/thumbnail_provider_versions.h').read_text(encoding='utf-8')
CMAKELIST = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8')
ISS = (ROOT / 'installer/Qiewer.iss').read_text(encoding='utf-8-sig')
PS1 = (ROOT / 'installer/qiewer-cmyk-thumbnail.ps1').read_text(encoding='utf-8-sig')
MAIN = (ROOT / 'src/main.cpp').read_text(encoding='utf-8')

# 1. EXR thumbnail must not draw badge; GIF and HDR must still draw badge
exr_block = RASTER[RASTER.index('case RasterKind::Exr:'):RASTER.index('case RasterKind::RadianceHdr:')]
assert 'RenderExrThumbnail(encoded, cx, bitmap)' in exr_block, "EXR thumbnail renderer missing"
assert 'thumbnail_badge::Draw(*bitmap, L"EXR")' not in exr_block, "EXR thumbnail must not draw format badge"
assert 'thumbnail_badge::Draw(*bitmap, L"GIF")' in RASTER, "GIF format badge must remain"
assert 'thumbnail_badge::Draw(*bitmap, L"HDR")' in RASTER, "HDR format badge must remain"

# 2. Version synchronization: 1.19.0 and cache revision 19
assert 'kRasterProvider[] = L"1.22.0";' in VERSIONS, "kRasterProvider version not bumped to 1.19.0"
assert 'VERSION "1.19.0"' in CMAKELIST, "CMake target VERSION for QiewerCmykThumbnail not updated"
assert '#define CmykThumbnailProviderVersion "1.22.0"' in ISS, "Inno Setup CmykThumbnailProviderVersion not updated"
assert '#define CmykThumbnailCacheRevision "22"' in ISS, "Inno Setup CmykThumbnailCacheRevision not bumped to 19"
assert "[string]$ProviderVersion = '1.22.0'" in PS1, "PowerShell script ProviderVersion not updated"
assert '[int]$CacheRevision = 22' in PS1, "PowerShell script CacheRevision not updated"

# 3. Main viewer: EXR must not auto-enter HDR 360 mode
dispatch = MAIN[MAIN.index('void DispatchDeferredAdvancedPreviewBrowse'):MAIN.index('struct PdfGalleryItemLayout')]
assert 'HasExtension(path, {L".hdr", L".pic"})' in dispatch, "autoHdr360 must only include .hdr and .pic"
assert 'HasExtension(path, {L".exr"' not in dispatch, "EXR must not be in autoHdr360"
assert 'advancedPreviewHost_.RequestBrowse2D(path, generation);' in dispatch, "EXR must route to 2D browse mode"

print("PASS: EXR behavior contract (self-drawn thumbnail badge, version 1.19.0, 2D open mode)")
