#!/usr/bin/env python3
import re
from pathlib import Path
from contract_effective_sources import read_effective_installer

ROOT = Path(__file__).resolve().parents[1]
CPP = (ROOT/'src/thumbnail_registration.cpp').read_text(encoding='utf-8-sig')
HDR = (ROOT/'src/thumbnail_registration.h').read_text(encoding='utf-8-sig')
ISS = read_effective_installer(ROOT)
VERS = (ROOT/'src/thumbnail_provider_versions.h').read_text(encoding='utf-8-sig')
CMAKE = (ROOT/'CMakeLists.txt').read_text(encoding='utf-8-sig')
PS1 = (ROOT/'installer/qiewer-cmyk-thumbnail.ps1').read_text(encoding='utf-8-sig')
POLICY = (ROOT/'src/image_format_policy.cpp').read_text(encoding='utf-8-sig')
PROBE = (ROOT/'external/QiewerAdvancedPreview/preview/src/preview_probe.cpp').read_text(encoding='utf-8-sig')

m = re.search(r'kAllSupportedThumbnailExtensions\s*=\s*\{(.*?)\};', CPP, re.S)
assert m, 'complete thumbnail extension table missing'
registered = set(re.findall(r'L"(\.[^"]+)"', m.group(1)))
# Browse policy and PreviewCore now derive their classifications from the same
# catalogue. Keep checking the independent registration table against it.
catalogue = (ROOT/'external/QiewerAdvancedPreview/preview/include/qiewer_preview/format_catalogue.h').read_text(encoding='utf-8-sig')
required = set(re.findall(r'\{L"(\.[A-Za-z0-9]+)",\s*FormatRoute::(?:HostRaster|DeferredPreview2D|Model3D)', catalogue))
assert 'DescribeFormat' in POLICY and 'DescribeFormat' in PROBE
required.add('.pdf')
assert len(required) == 64, sorted(required)
assert registered == required, f'missing={sorted(required-registered)} extra={sorted(registered-required)}'
assert 'std::array<const wchar_t*, 64> kAllSupportedThumbnailExtensions' in CPP
assert 'kRetiredThumbnailExtensions' in CPP and all(x in CPP for x in ('L".pxr"','L".iff"','L".eps"'))
detail = CPP[CPP.index('std::wstring ThumbnailProviderDetailText'): ]
assert 'L"PXR"' not in detail and 'L"IFF"' not in detail and 'L"EPS"' not in detail
assert 'for (const wchar_t* extension : kAllSupportedThumbnailExtensions)' in CPP
assert 'ExpectedHandlerForExtension(extension)' in CPP
assert 'UsesShellThumbnailProvider' in CPP
assert 'allSupportedOwnedCount' in HDR and 'allSupportedBindingCount' in HDR
assert '--thumbnail-takeover-all --no-shell-refresh' in ISS
assert 'TypeOverlay' not in CPP[CPP.index('bool ForceTakeoverPath'):CPP.index('bool RestoreTakeoverPath')]
assert 'kRasterProvider[] = L"1.25.0"' in VERS
assert 'VERSION "1.19.0"' in CMAKE
assert '#define CmykThumbnailProviderVersion "1.25.0"' in ISS
assert '#define CmykThumbnailCacheRevision "25"' in ISS
assert "[string]$ProviderVersion = '1.25.0'" in PS1
assert '[int]$CacheRevision = 25' in PS1
print('PASS: exact 64-format Qiewer browse set owns thumbnail routes; retired formats restore only; overlay stays independent')
