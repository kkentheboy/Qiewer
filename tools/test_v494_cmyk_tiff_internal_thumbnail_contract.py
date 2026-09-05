from pathlib import Path
from contract_effective_sources import read_effective_installer

ROOT = Path(__file__).resolve().parents[1]
cmake = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8-sig')
version = (ROOT / 'version.iss').read_text(encoding='utf-8-sig')
main = (ROOT / 'src/main.cpp').read_text(encoding='utf-8-sig')
thumb = (ROOT / 'src/thumbnail_registration.cpp').read_text(encoding='utf-8-sig')
thumb_h = (ROOT / 'src/thumbnail_registration.h').read_text(encoding='utf-8-sig')
settings = (ROOT / 'src/settings.cpp').read_text(encoding='utf-8-sig')
provider = (ROOT / 'tools/cmyk_thumbnail_fix/QiewerCmykThumbnail.cpp').read_text(encoding='utf-8-sig')
provider_versions = (ROOT / 'src/thumbnail_provider_versions.h').read_text(encoding='utf-8-sig')
installer = read_effective_installer(ROOT)
integrated = (ROOT / 'installer/qiewer-cmyk-thumbnail.ps1').read_text(encoding='utf-8-sig')

import re
_m = re.search(r'set\(QIEWER_VERSION \"([^\"]+)\"\)', cmake)
assert _m and f'#define QiewerVersion "{_m.group(1)}"' in version

assert 'VERSION "1.19.0"' in cmake
assert 'thumbnail_versions::kRasterProvider' in provider
assert 'kRasterProvider[] = L"1.23.0"' in provider_versions
assert '#define CmykThumbnailCacheRevision "23"' in installer
assert '754A66FE-D13E-445B-BA7E-579086FF282B' in provider
assert '941ABA94-C031-4E50-8A82-438105714A7A' in integrated

# Main viewer and every DecodePath-based bounded preview must share a CMYK path.
for token in (
    'GUID_WICPixelFormat32bppCMYK',
    'GUID_WICPixelFormat64bppCMYK',
    'GUID_WICPixelFormat40bppCMYKAlpha',
    'GUID_WICPixelFormat80bppCMYKAlpha',
    'CopyCanonicalCmyk8',
    'DecodeWicCmykSourceToSrgb',
    'ConvertCmykWithWicContextToSrgb',
    'SafeDefaultCmykProfile',
    'ConvertCmykToSrgbFallback',
):
    assert token in main

decode_start = main.index('HRESULT DecodeWicDecoder(')
decode_end = main.index('HRESULT DecodeWithWic(', decode_start)
decode = main[decode_start:decode_end]
assert decode.index('DecodeWicCmykSourceToSrgb') < decode.index('bool embeddedContextReported=false;')
assert 'const bool wicCmykSource' in decode
assert 'must never fall through to the generic' in decode

wic_cpp = (ROOT / 'src/wic_image_decode.cpp').read_text(encoding='utf-8')
assert 'IsWicCmykPixelFormat' in wic_cpp

# Explorer provider: takeover TIFF, but only CMYK/Separated is local; normal TIFF delegates.
get_start = provider.index('HRESULT STDMETHODCALLTYPE GetThumbnail(')
get_end = provider.index('private:', get_start)
get_thumb = provider[get_start:get_end]
assert 'if (kind == RasterKind::Tiff)' in get_thumb
assert 'IsTiffCmykStream(stream_, cmyk)' in get_thumb
assert 'if (!classificationKnown || !cmyk)' in get_thumb
assert 'return RenderWindowsPhotoThumbnail(stream_, cx, bitmap, alphaType);' in get_thumb
assert 'return RenderCmykTiffThumbnail(stream_, cx, bitmap);' in get_thumb
assert 'PhotometricInterpretation' in provider or '262u' in provider
assert 'RenderCmykTiffThumbnail(IStream* sourceStream' in provider
assert 'ExtractTiffIccProfile' in provider

assert 'kManagedThumbnailFormatCount = 14u' in thumb_h
assert 'kManagedThumbnailBindingCount = 19u' in thumb_h
assert 'bool tiffEnabled = false;' in thumb_h
managed = thumb[thumb.index('kManagedExtensions'):thumb.index('kThumbnailClsidValue')]
assert 'L".tif"' in managed and 'L".tiff"' in managed
assert 'TIFF：未接管' in thumb and 'TIFF：被其他程序覆盖' in thumb
assert 'PSD / PSB / AI / PDF / GIF / EXR / HDR/PIC / TGA / PXR / IFF / EPS / SVG / JPG / TIFF' in settings
assert "$Extensions = @('.gif', '.exr', '.hdr', '.pic', '.tga', '.pxr', '.iff', '.eps', '.svg', '.jpg', '.jpeg', '.jpe', '.jfif', '.tif', '.tiff')" in integrated
assert '$RetiredExtensions = @()' in integrated

print('PASS: v4.5.97 CMYK TIFF main/selection/internal/Explorer thumbnail unification contract')
