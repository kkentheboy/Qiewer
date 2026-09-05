from pathlib import Path
from contract_effective_sources import read_effective_installer

ROOT = Path(__file__).resolve().parents[1]
provider = (ROOT / 'tools/cmyk_thumbnail_fix/QiewerCmykThumbnail.cpp').read_text(encoding='utf-8-sig')
provider_versions = (ROOT / 'src/thumbnail_provider_versions.h').read_text(encoding='utf-8-sig')
decoder = (ROOT / 'src/jpeg_fast_decoder.cpp').read_text(encoding='utf-8-sig')
thumb = (ROOT / 'src/thumbnail_registration.cpp').read_text(encoding='utf-8-sig')
installer = read_effective_installer(ROOT)
integrated = (ROOT / 'installer/qiewer-cmyk-thumbnail.ps1').read_text(encoding='utf-8-sig')
version = (ROOT / 'version.iss').read_text(encoding='utf-8-sig')

current = '754A66FE-D13E-445B-BA7E-579086FF282B'
legacy_110 = '941ABA94-C031-4E50-8A82-438105714A7A'
previous = 'C33C974B-EB69-45D6-974D-C3D46AFECA3F'
assert current in provider and current in thumb and current in integrated
assert legacy_110 in integrated
assert previous in thumb and previous in integrated
assert 'thumbnail_versions::kRasterProvider' in provider
assert 'kRasterProvider[] = L"1.23.0"' in provider_versions
assert '#define CmykThumbnailCacheRevision "23"' in installer

# Photoshop Adobe APP14 transform 2 / YCCK must normalize the four output
# components before the normal CMYK ICC/fallback path. Do not regress this to
# the raw inverted tuple that produced the purple/green thumbnail.
assert 'info.jpeg_color_space == JCS_YCCK' in decoder
assert 'info.saw_Adobe_marker != FALSE' in decoder
assert 'info.Adobe_transform == 0u || info.Adobe_transform == 2u' in decoder
for channel in range(4):
    assert f'pixel[{channel}] = static_cast<BYTE>(255u - pixel[{channel}]);' in decoder

jpeg_start = provider.index('HRESULT RenderJpegThumbnail(')
jpeg_end = provider.index('HRESULT RenderCmykTiffThumbnail(', jpeg_start)
jpeg = provider[jpeg_start:jpeg_end]
assert 'DecodeJpegFastMemory' in jpeg
assert 'ConvertIccCmykToSrgb' in jpeg
assert 'SafeDefaultCmykProfile' in jpeg
assert 'ConvertCmykFallback' in jpeg
assert 'CreateDecoderFromStream' not in jpeg

# Critical 4.5.97 dispatch fix: active Qiewer.Image must resolve to this provider.
assert 'kQiewerImageProgIdThumbnailKey' in thumb
assert 'WriteGenericImageProgIdThumbnailBindingForCurrentUser' in thumb
assert 'Set-DefaultValue $GenericImageHandlerPath $Clsid' in integrated
assert 'InstallCmykThumbnailProvider' in installer

# Shared ProgID must not broaden custom decode scope.
get_start = provider.index('HRESULT STDMETHODCALLTYPE GetThumbnail')
get_end = provider.index('private:', get_start)
get_thumb = provider[get_start:get_end]
assert 'if (kind == RasterKind::Tiff)' in get_thumb
assert 'if (kind == RasterKind::Unknown)' in get_thumb
unknown_pos = get_thumb.index('if (kind == RasterKind::Unknown)')
assert unknown_pos < get_thumb.index('std::vector<BYTE> encoded;', unknown_pos)

print('PASS: v4.5.97 Photoshop YCCK normalization + Qiewer.Image shell dispatch contract')
