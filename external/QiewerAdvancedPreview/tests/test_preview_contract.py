from pathlib import Path
import re, sys
ROOT=Path(__file__).resolve().parents[1]
errors=[]
def check(cond,msg):
    if not cond: errors.append(msg)
def text(rel): return (ROOT/rel).read_text(encoding='utf-8',errors='replace')
check(text('VERSION.txt').strip()=='0.3.1','VERSION.txt != 0.3.1')
cm=text('CMakeLists.txt')
for token in ['QiewerPreviewCore','QiewerPreviewBridge','ModelPeekHarness','OpenEXR::OpenEXR']:
    check(token in cm,f'CMake missing {token}')
api=text('preview/include/qiewer_preview/preview_api.h')
for token in ['PreviewCapability','AdvancedPreviewMode','BrowseLoadPolicy','PreviewToolbarProfile','PreviewCommand']:
    check(token in api,f'API missing {token}')
session=text('preview/include/qiewer_preview/preview_session.h')
for token in ['PrepareBrowse2D','PrepareAdvanced','PrepareEnvironment','Commit(','currentGeneration','CurrentPath']:
    if token=='CurrentPath': continue
    check(token in session,f'Session contract missing {token}')
# Core and integration own no scheduler/window creation. D3D renderer may call Win32 surface APIs, but not CreateWindow/message scheduling.
forbidden=['CreateWindowW','CreateWindowExW','GetOpenFileNameW','PostMessageW(','WM_APP +','std::thread','std::jthread']
for folder in ['preview','integration/qiewer']:
    for p in (ROOT/folder).rglob('*'):
        if p.suffix.lower() not in {'.h','.hpp','.cpp','.c'}: continue
        s=p.read_text(encoding='utf-8',errors='replace')
        for tok in forbidden:
            check(tok not in s,f'Forbidden host/scheduler token {tok!r} in {p.relative_to(ROOT)}')
renderer_h=text('preview/include/qiewer_preview/preview_renderer.h')
check('NativeSurfaceHandle hostSurface' in renderer_h,'Renderer is not bound through host-owned NativeSurfaceHandle')
check('HWND host' not in renderer_h and '#include <windows.h>' not in renderer_h,'Public renderer header leaks HWND instead of host handle')
renderer=text('preview/src/preview_renderer.cpp')
check('if(!img.equirectangular&&!img.suggestedEquirectangular)return;' in renderer,'Suggested 2:1 HDR cannot be committed as environment')
check('DXGI_FORMAT_R16G16B16A16_FLOAT' in renderer,'RGBA16F HDR path missing')
check('image360_=false;' in renderer,'Normal HDR browse must not auto-enter 360 before button click')
check('imageZoom_' in renderer and 'imagePanX_' in renderer,'Preview-owned 2D zoom/pan missing')
check('DXGI_FORMAT_D32_FLOAT' in renderer and 'D3D11_COMPARISON_LESS' in renderer,'Depth precision regression')
# HLSL sampler identifiers passed to Sample/SampleLevel must be declared.
for shader in re.findall(r'R"\((.*?)\)";',renderer,re.S):
    decl=set(re.findall(r'SamplerState\s+(\w+)\s*:',shader))
    used=set(re.findall(r'\.Sample(?:Level)?\s*\(\s*(\w+)',shader))
    missing=used-decl
    check(not missing,f'HLSL uses undeclared samplers: {sorted(missing)}')
probe=text('preview/src/preview_probe.cpp')
check('std::array<const wchar_t*, 51>' not in probe,'Brittle fixed HostRaster extension count remains')
catalogue=text('preview/include/qiewer_preview/format_catalogue.h')
check('DescribeFormat' in probe and 'format_catalogue.h' in probe,
      'Preview probe does not use the shared format catalogue')
for token in ['L".svg"', 'L".exr"', 'L".hdr"',
              'L".pic"', 'L".tga"', 'L".dds"', 'L".fbx"', 'L".obj"',
              'L".stl"', 'L".glb"', 'L".gltf"']:
    check(token in catalogue, f'Format catalogue missing {token}')
check('L".pdf"' not in catalogue, 'PDF must remain under the document route authority')
check('L".apng"' not in catalogue, 'APNG must not be added to generic browse support')
for ext in ['jpg', 'jpeg', 'jpe', 'jfif']:
    jpeg_entry = re.search(
        rf'\{{L"\.{ext}",\s*FormatRoute::HostRaster,([^}}]+)\}}', catalogue)
    check(jpeg_entry is not None and 'FormatFeature::JpegFamily' in jpeg_entry.group(1),
          f'.{ext} must share the catalogue JPEG-family capability')
svg_entry=catalogue[catalogue.index('L".svg"'):catalogue.index('L".psd"')]
check('FormatRoute::HostRaster' in svg_entry and
      'FormatFeature::SequenceCandidate' not in svg_entry and
      'FormatFeature::ViewportPrefetch' not in svg_entry and
      'FormatFeature::VectorShell' not in svg_entry,
      'SVG catalogue entry must keep vector/Shell semantics out of sequence/viewport policy')
ai_entry = re.search(r'\{L"\.ai",\s*FormatRoute::HostRaster,([^}]+)\}', catalogue)
check(ai_entry is not None and 'FormatFeature::Ai' in ai_entry.group(1) and
      'FormatFeature::SequenceCandidate' not in ai_entry.group(1),
      'AI must remain outside numbered file-sequence eligibility in the shared catalogue')
host_file_scan = ROOT.parent.parent / 'src' / 'file_scan.cpp'
if host_file_scan.is_file():
    file_scan = host_file_scan.read_text(encoding='utf-8', errors='replace')
    sequence_index_start = file_scan.index('IndexFolderSequenceCandidatesInternal(')
    sequence_index_end = file_scan.index('struct ExplorerViewHandles', sequence_index_start)
    sequence_index = file_scan[sequence_index_start:sequence_index_end]
    sequence_detection_start = file_scan.index('SequenceDetection DetectImageSequence(')
    sequence_detection = file_scan[sequence_detection_start:]
    check('IndexFolderSequenceCandidates(result.files, shouldCancel)' in file_scan and
          'ShouldRunSequenceDetection(candidate.wstring())' in sequence_index and
          'L".ai"' not in sequence_index,
          'Folder indexing must use the catalogue-backed sequence predicate without an AI exception')
    check('ShouldRunSequenceDetection(currentPath)' in sequence_detection and
          'L".ai"' not in sequence_detection,
          'Direct sequence detection must use the catalogue-backed predicate without an AI exception')
for ext in ['L".exr"', 'L".hdr"', 'L".pic"', 'L".tga"', 'L".dds"']:
    check(re.search(rf'\{{{re.escape(ext)},\s*FormatRoute::DeferredPreview2D', catalogue) is not None,
          f'{ext} must remain DeferredPreview2D')
for ext in ['L".fbx"', 'L".obj"', 'L".stl"', 'L".glb"', 'L".gltf"']:
    check(re.search(rf'\{{{re.escape(ext)},\s*FormatRoute::Model3D', catalogue) is not None,
          f'{ext} must remain Model3D')
check('FormatFeature::FastPathPredecode' in catalogue and
      'L".rle",  FormatRoute::HostRaster, kCommonHostRaster' in catalogue,
      'Catalogue changed the existing fast-path boundary for RLE')
jxr_entry = re.search(r'\{L"\.jxr",\s*FormatRoute::HostRaster,([^}]+)\}', catalogue)
check(jxr_entry is not None and 'kCommonHostRaster' in jxr_entry.group(1) and
      'FormatFeature::FastPathPredecode' not in jxr_entry.group(1),
      'Catalogue changed the existing fast-path boundary for JXR')
check('kPbrHostRaster' in catalogue, 'Catalogue lost the shared PBR host-raster feature set')
loaders=text('preview/src/asset_loaders.cpp')
pbr_extension_filter=loaders[loaders.index('static bool IsImageExt('):loaders.index('bool LoadTexturePreview(')]
check('DescribeFormat' in pbr_extension_filter and 'FormatFeature::PbrCandidate' in pbr_extension_filter,
      'PBR material loader must consume the probe catalogue instead of a second extension list')
for ext in ['L".bmp"', 'L".jpg"', 'L".jpeg"', 'L".png"', 'L".tif"',
            'L".tiff"', 'L".webp"', 'L".tga"', 'L".dds"']:
    check(ext in catalogue and
          re.search(rf'\{{{re.escape(ext)},\s*FormatRoute::(?:HostRaster|DeferredPreview2D)', catalogue),
          f'PBR catalogue entry missing {ext}')
check('envmap' in probe and 'suggestedEnvironment' in probe,'EXR environment header probe missing')
probe_exr=probe[probe.index('bool ProbeExr'):probe.index('bool ProbeRadiance')]
probe_radiance=probe[probe.index('bool ProbeRadiance'):probe.index('void ProbeSimpleTextureHeader')]
check('out.capabilities |= PreviewCapability::Hdr360;' in probe_exr,
      'Valid EXR must expose explicit Advanced HDR entry')
check('out.capabilities |= PreviewCapability::Hdr360;' in probe_radiance,
      'Valid HDR/PIC must expose explicit Advanced HDR entry')
check('PrimePbrDirectoryIndex' in probe and 'gPbrDirectoryIndexes' in probe,'PBR directory index cache missing')
pbr_probe=probe[probe.index('bool ProbePbrNames'):probe.index('bool ProbeExr')]
check('directory_iterator' not in pbr_probe,'PBR lightweight probe still rescans the folder')
check('LookupPbrKindMask' in pbr_probe,'PBR lightweight probe does not use the cached index')
check('ToggleImageFitAndActual' in renderer and 'SetImageActualSize' in renderer,'Preview-owned 2D fit/actual controls missing')
check('if(w==width_&&h==height_&&rtv_)return;' in renderer,'Redundant D3D ResizeBuffers guard missing')
route=text('integration/qiewer/qiewer_preview_route.cpp')
check('PlaceholderOnly' in route and 'DeferredPreview2D' in route,'Lazy browse routes missing')
check('ShouldRunSequenceDetection' in route,'Sequence filter missing')
session_cpp=text('preview/src/preview_session.cpp')
check('image.suggestedEquirectangular = true;' in session_cpp,'Explicit Advanced HDR entry must opt valid HDR images into 360 inspection')
check('bool PreviewSession::PromoteBrowse2DToHdr360()' in session_cpp and
      'presentation_ != SessionPresentation::BrowsePreview2D || !renderer_.Can360()' in session_cpp and
      'activeMode_ = AdvancedPreviewMode::Hdr360;' in session_cpp,
      'Browse2D -> HDR360 promotion state transition missing')
bridge_h=text('integration/qiewer/qiewer_preview_bridge.h')
check('PromoteBrowse2DToHdr360() { return session_.PromoteBrowse2DToHdr360(); }' in bridge_h,
      'Bridge is missing Browse2D -> HDR360 promotion adapter')
bridge=text('integration/qiewer/qiewer_preview_bridge.cpp')
check('currentGeneration != generation_' in bridge,'Bridge stale generation rejection missing')
check('BuildPreviewButtonState' in bridge,'Bridge button state not capability-driven')
# When the module lives inside Qiewer, verify the current host integration.
mainline=ROOT.parent.parent/'src'/'main.cpp'
integration_text=''
if mainline.is_file(): integration_text=mainline.read_text(encoding='utf-8',errors='replace')
if integration_text:
    check('advancedPreviewButton_' in integration_text,'Qiewer integration missing advanced preview button')
# PBR export is owned by AdvancedPreviewHost, so keep its publication boundary
# in this existing PBR contract even though the preview-module unit target does
# not compile the application host.  This catches regressions back to writing
# the final path directly or allowing a worker-time target re-query to replace
# the UI's overwrite/new-file authorization.
hostline=ROOT.parent.parent.parent/'src'/'advanced_preview_host.cpp'
host_text=''
if hostline.is_file(): host_text=hostline.read_text(encoding='utf-8',errors='replace')
if host_text:
    for token in [
        'PbrExportAuthorization',
        'FileIdentityQuerySite::Ui',
        'targetIdentity',
        'targetExists',
        'CreatePbrExportStage',
        'CREATE_NEW',
        'WriteFile',
        'FlushFileBuffers',
        'QueryFileHandleIdentity',
        'FileCommitTransaction::PublishNew',
        'FileCommitTransaction::ReplaceSource',
        'stage->identity',
    ]:
        check(token in host_text, f'PBR host export boundary missing {token}')
    check('std::ios::trunc' not in host_text,
          'PBR host must not truncate the final output directly')
    check('WriteBytes(outputPath' not in host_text,
          'PBR host must not write bytes to the final path directly')
prep=text('tools/prepare_deps.ps1')
for token in ["$OpenExrVersion = '3.3.12'","$ImathVersion = '3.1.12'","$UfbxRevision = 'fcc5d6ba444cfd3eb80677dba5e37e493941abe5'","$CgltfRevision = '85cd62382dfea638278962690cf515023f33ed00'"]:
    check(token in prep,f'Dependency pin missing: {token}')
# Model material presets are presentation-only and select defaults from actual
# referenced source resources, never from loader placeholder material slots.
material_api=text('preview/include/qiewer_preview/preview_api.h')
for token in ['enum class ModelMaterialPreset','Gray = 0','White = 1','Original = 2',
              'Gold = 3','Silver = 4','Skin = 5','Clay = 6',
              'DefaultModelMaterialPreset','EffectiveModelMaterialPreset',
              'enum class ModelShadingMode','kDefaultModelShadingAngleDeg',
              'kMaxModelShadingAngleDeg','IsValidModelShadingMode','IsValidModelShadingAngle']:
    check(token in material_api,f'Model material/shading preset API missing {token}')
check('ToggleSmoothShading' not in material_api,'Retired ToggleSmoothShading command must stay removed')
asset=text('preview/include/qiewer_preview/preview_asset.h')
check('bool sourceAuthored = false;' in asset and
      'AnalyzeModelMaterialAvailability' in asset and
      'submesh.materialIndex >= model.materials.size()' in asset,
      'Source material capability must ignore unused/default placeholder slots')
loaders=text('preview/src/asset_loaders.cpp')
check(loaders.count('md.sourceAuthored = true;') >= 2,
      'Both supported model material loaders must mark authored material records')
renderer_h=text('preview/include/qiewer_preview/preview_renderer.h')
renderer_cpp=text('preview/src/preview_renderer.cpp')
for token in ['SetModelMaterialPreview','HasOriginalModelMaterial','HasOriginalModelTexture',
              'PrepareShadingGeometry','CommitShadingGeometry','RestoreOriginalShadingGeometry']:
    check(token in renderer_h,
          f'Model material/shading renderer API missing from its public header: {token}')
check('SetModelMaterialPreview' in renderer_cpp,
      'Model material renderer setter implementation is missing')
check('DefaultModelMaterialPreset(hasOriginalModelTexture_)' in renderer_cpp and
      'EffectiveModelMaterialPreset(preferredModelMaterialPreset_,hasOriginalModelMaterial_)' in renderer_cpp,
      'Model preset default/capability must distinguish texture availability from authored materials')
check('materialOverride' in renderer_cpp and 'ModelMaterialParameters(modelMaterialPreset_)' in renderer_cpp and
      'if(materialOverride||mg.data.alphaMode!=AlphaMode::Blend)' in renderer_cpp,
      'Non-original presets must override draw uniforms and use the opaque depth-write pass')
check('if(shadingParams.y>0.0)' in renderer_cpp and 'float wrappedDiffuse=' in renderer_cpp and
      'float terminatorBand=' in renderer_cpp and 'float backscatter=' in renderer_cpp and
      'not volumetric SSS' in renderer_cpp,
      'Skin preset must use its guarded warm terminator and thin-surface scattering approximation')
session_h=text('preview/include/qiewer_preview/preview_session.h')
check('SetModelMaterialPreview(ModelMaterialPreset preset)' in session_h and
      'SetModelShadingMode(ModelShadingMode mode' in session_h and
      'activeMode_ == AdvancedPreviewMode::Model3D' in session_h,
      'PreviewSession must guard material/shading controls to Model3D')
# Model3D is preview-only. Extend the existing source validation to catch an
# accidental restoration of the retired UI/worker/algorithm build chain.
# Keep the IPC retired-ID behavior tests and the independent PBR path intact.
retired_symbols = re.compile(
    r'ModelOptimize|modelOptimize|model_optimize|previewOptimize|PreviewOptimize|'
    r'OptimizeModel|SwitchModelVariant|ModelSwitchVariant|ExportOptimizedModel|'
    r'RequestModelExport|ModelExportFormat|OptimizedModelResult|'
    r'RunModelOptimizePipeline|PackOptimizeOptions|UnpackOptimizeOptions|'
    r'PrepareModelFromData|ReplaceModelPreservingView|meshoptimizer|xatlas|'
    r'instant_remesher|mesh_optimize_pipeline|unlit_texture_transfer|model_exporter|'
    r'模型优化|重拓扑', re.IGNORECASE)
retired_paths = [
    'preview/include/qiewer_preview/optimize', 'preview/src/optimize',
    'tests/model_optimize_tests.cpp', 'tests/model_feature_geometry_tests.inc',
    'third_party/meshoptimizer', 'third_party/xatlas',
    'licenses/meshoptimizer-LICENSE.txt', 'licenses/xatlas-LICENSE.txt',
]
for rel in retired_paths:
    path = ROOT / rel
    check(not path.is_file() and not (path.is_dir() and any(p.is_file() for p in path.rglob('*'))),
          f'Retired Model3D optimization source remains: {rel}')
production = [ROOT / 'CMakeLists.txt', ROOT / 'tools/prepare_deps.ps1',
              ROOT / 'tools/model_worker.cpp']
for folder in ['preview', 'integration', 'demo']:
    production.extend(p for p in (ROOT / folder).rglob('*')
                      if p.is_file() and p.suffix.lower() in {'.h', '.hpp', '.cpp', '.c', '.inc'})
host_root = ROOT.parent.parent
if (host_root / 'src/main.cpp').is_file():
    for rel in ['src/ui/model_optimize_panel.h', 'src/ui/model_optimize_panel.cpp']:
        check(not (host_root / rel).exists(), f'Retired Model3D UI source remains: {rel}')
    production.append(host_root / 'CMakeLists.txt')
    production.extend(p for p in (host_root / 'src').rglob('*')
                      if p.is_file() and p.suffix.lower() in {'.h', '.hpp', '.cpp', '.c', '.inc'}
                      and p.name != 'model_worker_protocol.h')
    # The protocol intentionally documents the retired IDs. The worker test
    # checks their rejection; this source scan must not flag that documentation.
    protocol = (host_root / 'src/ipc/model_worker_protocol.h').read_text(encoding='utf-8')
    protocol_code = re.sub(r'//[^\n]*|/\*.*?\*/', '', protocol, flags=re.S)
    check(retired_symbols.search(protocol_code) is None,
          'Retired Model3D optimization IPC declarations have returned')
for path in production:
    source = path.read_text(encoding='utf-8', errors='replace')
    match = retired_symbols.search(source)
    check(match is None, f'Retired Model3D optimization reference in {path}: '
          f'{match.group(0) if match else ""}')
# No legacy EXR-only public nomenclature after refactor.
for p in list((ROOT/'preview/include').rglob('*.h'))+list((ROOT/'integration').rglob('*.h')):
    s=p.read_text(encoding='utf-8',errors='replace')
    for tok in ['ExrImageData','PreparedHdr','CommitExr','ToggleExr']:
        check(tok not in s,f'Legacy public name {tok} in {p.relative_to(ROOT)}')
if errors:
    print('PreviewCore 0.3.1 contract: FAILED')
    for e in errors: print(' -',e)
    sys.exit(1)
print('PreviewCore 0.3.1 contract: OK')
