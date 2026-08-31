#!/usr/bin/env python3
from pathlib import Path
from contract_effective_sources import read_effective_installer

ROOT = Path(__file__).resolve().parents[1]
ASSET = (ROOT/'external/QiewerAdvancedPreview/preview/src/asset_loaders.cpp').read_text(encoding='utf-8-sig')
RENDER = (ROOT/'external/QiewerAdvancedPreview/preview/src/preview_renderer.cpp').read_text(encoding='utf-8-sig')
MAIN = (ROOT/'src/main.cpp').read_text(encoding='utf-8-sig')
HOST = (ROOT/'src/advanced_preview_host.cpp').read_text(encoding='utf-8-sig')
HOST_H = (ROOT/'src/advanced_preview_host.h').read_text(encoding='utf-8-sig')
THUMB = (ROOT/'thumbnail/QiewerThumbnail.cpp').read_text(encoding='utf-8-sig')
PROBE = (ROOT/'tools/thumbnail_provider_probe.cpp').read_text(encoding='utf-8-sig')
ISS = read_effective_installer(ROOT)
VALIDATE = (ROOT/'external/QiewerAdvancedPreview/tools/validate_source.py').read_text(encoding='utf-8-sig')

# EXR: decode is displayWindow-sized, dataWindow is placed at its real offset,
# only full-res HALF/FLOAT RGB layers are accepted, and diagnostics bracket GPU upload.
exr = ASSET[ASSET.index('static bool LoadExrFile'):ASSET.index('struct RadianceInfo')]
for token in ('header.dataWindow()', 'header.displayWindow()', 'copyMinX', 'copyMinY',
              'display.min.x', 'display.min.y', 'IsHdrColorChannel',
              'OPENEXR_IMF_NAMESPACE::HALF', 'rowStride', 'MaybeDumpExrCpuReference(out)'):
    assert token in exr, token
assert 'out.width=displayW' in exr and 'out.height=displayH' in exr
assert 'std::memcpy(out.rgba16.data()' in exr
assert 'QIEWER_EXR_CPU_REFERENCE' in ASSET
assert 'channel->type == OPENEXR_IMF_NAMESPACE::HALF' in ASSET
assert 'channel->type == OPENEXR_IMF_NAMESPACE::FLOAT' in ASSET
assert 'dataH=static_cast<int>(dataH64)' not in ASSET  # MSVC /WX: do not reintroduce unused local
hdr_upload = RENDER[RENDER.index('static bool HdrUploadDiagnosticEnabled'):RENDER.index('bool D3D11PreviewRenderer::CreateGeometryBuffers')]
for token in ('QIEWER_EXR_GPU_UPLOAD_VERIFY', 'DXGI_FORMAT_R16G16B16A16_FLOAT',
              'mapped.RowPitch', 'UpdateSubresource', 'D3D11_RESOURCE_MISC_GENERATE_MIPS', 'GenerateMips', 'VerifyHdrUploadRoundTrip'):
    assert token in hdr_upload, token
# Automatic display mapping remains; no user/manual exposure surface is reintroduced.
assert 'exposure' not in RENDER.lower()
assert 'kButtonPreviewExposure' not in MAIN and 'previewExposureButton_' not in MAIN
# “曝光” now intentionally exists only in the non-destructive image EditSession.
assert 'kEditorColorExposure' in MAIN and 'CreateOwnerButton(L"曝光 0.0"' in MAIN

# Explorer model thumbnails: the COM provider delegates actual asset rendering to a bounded helper, then overlays only the type badge.
provider = THUMB[THUMB.index('class QiewerModelThumbnailProvider'):THUMB.index('class QiewerImageIconHandler')]
assert 'CreateRenderedModelThumbnail' in provider and 'IInitializeWithFile' in provider
assert 'QiewerModelPreviewHost.exe' in THUMB and 'JOB_OBJECT_LIMIT_PROCESS_MEMORY' in THUMB
for fmt in ('FBX','OBJ','STL','GLB','GLTF'):
    assert f'L"{fmt}"' in THUMB
assert '--model-thumbnails' in PROBE and 'RunModelRenderedThumbnailProbe()' in PROBE
assert 'CreateModelProvider' in PROBE and 'GetThumbnail(192u' in PROBE
assert 'bitmap && alpha == WTSAT_ARGB && bitmapShape && actualModelContent' in PROBE
for token in ('transparentCorner', 'opaqueModelCenter', 'opaqueBadge'):
    assert token in PROBE

# Installer binds/backs up/restores every Explorer lookup route without touching icon providers.
for route in (
    "'Software\\Classes\\' + Ext + '\\ShellEx\\' + ThumbnailHandlerGuid",
    "'Software\\Classes\\SystemFileAssociations\\' + Ext + '\\ShellEx\\' + ThumbnailHandlerGuid",
    "'Software\\Classes\\' + ProgId + '\\ShellEx\\' + ThumbnailHandlerGuid",
):
    assert route in ISS, route
for ext, prog in (('.fbx','FbxProgIdName'),('.obj','ObjProgIdName'),('.stl','StlProgIdName'),('.glb','GlbProgIdName'),('.gltf','GltfProgIdName')):
    assert f"BackupAndBindModelThumbnail('{ext}', {prog})" in ISS
    assert f"RestoreOneModelThumbnailBinding('{ext}', {prog})" in ISS
model_bind = ISS[ISS.index('procedure BackupAndBindModelThumbnail('):ISS.index('procedure ConfigureSelectedCapabilities;')]
assert "\\DefaultIcon" not in model_bind and "\\IconHandler" not in model_bind
assert "RunQiewerThumbnailCommand('--thumbnail-takeover-all --no-shell-refresh'" in ISS

# F viewport thumbnail browser is the only normal browser; compare toggles pane under cursor.
for legacy in ('ThumbnailStrip','thumbnailStrip','thumbnailGapAnimation','navigationThumbnail','navigationActiveFrame'):
    assert legacy not in MAIN, legacy
assert "key == 'F'" in MAIN and 'ToggleViewportThumbnailBrowserAtCursor();' in MAIN
assert 'ComparePaneAtPoint(point.x, point.y)' in MAIN
assert 'ToggleCompareThumbnailBrowser' in MAIN and 'BeginCompareThumbnailBrowserTransition' in MAIN
assert 'DrawNormalThumbnailBrowser();' in MAIN and 'HandleNormalThumbnailBrowserClick' in MAIN

# 3D: folder browsing stays on a static model preview; realtime is activated by
# first interaction. Direct Explorer/CLI model launches may enter realtime immediately.
probe_completion = MAIN[MAIN.index('CompletionKind::Probe'):MAIN.index('CompletionKind::Browse2D')]
assert 'EnterAdvancedPreview();' not in probe_completion
assert 'modelStaticPreviewActive_ = true;' in MAIN
assert 'StageCurrentModelRealtime();' in MAIN
assert 'ActivateModelRealtimeFromInteraction' in MAIN
assert 'startupDirectModelEntryPending_' in MAIN
assert '3D 模型：点击高级预览' not in MAIN
resize = HOST[HOST.index('void AdvancedPreviewHost::Resize('):HOST.index('void AdvancedPreviewHost::RefreshSurfaceVisibility()')]
assert 'bridge_.Resize' in resize and 'RefreshSurfaceVisibility' in resize and 'bridge_.Render();' in resize
visibility = HOST[HOST.index('void AdvancedPreviewHost::RefreshSurfaceVisibility()'):HOST.index('void AdvancedPreviewHost::HideSurface()')]
assert 'SWP_SHOWWINDOW' in visibility and 'SetWindowPos(surface_, HWND_TOP' in visibility
assert 'lerp(0.095,0.0,saturate(i.uv.y))' in RENDER
assert 'PreviewCommand::Previous' not in (ROOT/'external/QiewerAdvancedPreview/preview/src/preview_probe.cpp').read_text(encoding='utf-8-sig').split('model{',1)[1].split('};',1)[0]

# File-format badge: independent from orange navigation band; compare two-line badge equals box height.
current = MAIN[MAIN.index('void DrawCurrentImageInfo'):MAIN.index('void Paint()', MAIN.index('void DrawCurrentImageInfo'))]
compare = MAIN[MAIN.index('void DrawComparePaneInfo'):MAIN.index('void DrawCompressionSummary', MAIN.index('void DrawComparePaneInfo'))]
for block in (current, compare):
    assert 'formatBadgeRect' in block
    assert 'DrawNavigationMetadataBand(formatBadgeRect)' not in block
assert 'DrawNavigationMetadataBand(backgroundRect);' in current
assert 'DrawNavigationMetadataBand(box);' in compare
assert 'const float formatBadgeHeight = boxHeight;' in compare
assert 'const float formatBadgeTop = box.top;' in compare

# AdvancedPreview source validation ignores generated/build dependency trees instead of false-failing.
for ignored in ('"build"','"_deps"','"generated"'):
    assert ignored in VALIDATE
assert 'if ignored(path)' in VALIDATE

# PBR deterministic fixture, authored-map priority, latest-only worker, and subdivided cube Height support.
fixture_dir = ROOT/'tools/test_assets/pbr_fixture'
for name in ('Fixture_BaseColor.png','Fixture_Normal.png','Fixture_Roughness.png','Fixture_Metallic.png',
             'Fixture_AO.png','Fixture_Height.png','Fixture_Environment.hdr'):
    assert (fixture_dir/name).is_file(), name
material = ASSET[ASSET.index('static bool BuildMaterialFromFolder'):ASSET.index('static void AddQuad')]
for authored in ('if (!mat.normalTexture)', 'if (!mat.roughnessTexture)', 'if (!mat.aoTexture)',
                 'if (!mat.heightTexture)', 'if (!mat.metallicTexture'):
    assert authored in material
assert 'generated:normal' in material and '!mat.normalTexture&&!generated->normal.Empty()' in material
cube = ASSET[ASSET.index('static void AddSubdividedCubeFace'):ASSET.index('bool LoadPbrMaterialPreview')]
assert 'constexpr int n=32;' in cube and cube.count('AddSubdividedCubeFace(m,n') == 6
assert 'std::optional<WorkRequest> pending_' in HOST_H
queue = HOST[HOST.index('void AdvancedPreviewHost::Queue('):HOST.index('void AdvancedPreviewHost::RequestProbe')]
assert 'pending_ = std::move(request);' in queue
worker = HOST[HOST.index('void AdvancedPreviewHost::WorkerMain'):HOST.index('void AdvancedPreviewHost::Resize')]
assert 'request = std::move(*pending_);' in worker and 'pending_.reset();' in worker

print('PASS: v4.5.99 EXR/actual-model-thumbnail/F/3D/badge/PBR validation contract')
