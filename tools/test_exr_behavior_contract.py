#!/usr/bin/env python3
"""Contract test for EXR thumbnail badge removal, provider version bump, and 2D open mode."""

from pathlib import Path
import sys
from contract_effective_sources import read_effective_installer

ROOT = Path(__file__).resolve().parents[1]
RASTER = (ROOT / 'tools/cmyk_thumbnail_fix/QiewerCmykThumbnail.cpp').read_text(encoding='utf-8')
VERSIONS = (ROOT / 'src/thumbnail_provider_versions.h').read_text(encoding='utf-8')
CMAKELIST = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8')
ISS = read_effective_installer(ROOT)
PS1 = (ROOT / 'installer/qiewer-cmyk-thumbnail.ps1').read_text(encoding='utf-8-sig')
MAIN = (ROOT / 'src/main.cpp').read_text(encoding='utf-8')

# 1. GIF, EXR and HDR must all route through the shared requested-label badge helper.
exr_block = RASTER[RASTER.index('case RasterKind::Exr:'):RASTER.index('case RasterKind::RadianceHdr:')]
assert 'RenderExrThumbnail(encoded, cx, bitmap)' in exr_block, "EXR thumbnail renderer missing"
assert 'RequestedRasterBadgeLabel' in RASTER, "requested raster badge routing is missing"
assert 'AddRequestedRasterBadge' in RASTER, "shared raster badge application is missing"
for label in ('GIF', 'EXR', 'HDR'):
    assert f'L"{label}"' in RASTER, f"{label} format badge must remain"

# 2. Version synchronization: provider 1.25.0 and cache revision 25.
assert 'kRasterProvider[] = L"1.25.0";' in VERSIONS, "kRasterProvider version is stale"
assert 'VERSION "1.19.0"' in CMAKELIST, "CMake target VERSION for QiewerCmykThumbnail not updated"
assert '#define CmykThumbnailProviderVersion "1.25.0"' in ISS, "Inno Setup CmykThumbnailProviderVersion not updated"
assert '#define CmykThumbnailCacheRevision "25"' in ISS, "Inno Setup CmykThumbnailCacheRevision not updated"
assert "[string]$ProviderVersion = '1.25.0'" in PS1, "PowerShell script ProviderVersion not updated"
assert '[int]$CacheRevision = 25' in PS1, "PowerShell script CacheRevision not updated"

# 3. Main viewer: normal browsing is always flat 2D; automatic HDR360 switching is absent.
dispatch = MAIN[MAIN.index('void DispatchDeferredAdvancedPreviewBrowse'):MAIN.index('struct PdfGalleryItemLayout')]
assert 'Normal browsing is always flat 2D' in dispatch, "normal browse must remain flat 2D"
assert 'allowAutomaticHdr360' not in dispatch and 'EnterAdvancedPreviewHdrAuto' not in dispatch, "automatic HDR360 switching must be absent"
assert 'advancedPreviewHost_.RequestBrowse2D(path, generation);' in dispatch, "deferred browse must route to 2D browse mode"

print("PASS: EXR behavior contract (shared thumbnail badge, provider 1.25.0, 2D open mode)")
