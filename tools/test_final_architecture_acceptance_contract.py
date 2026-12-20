#!/usr/bin/env python3
from pathlib import Path
import re
import subprocess
import sys

from viewer_app_source import (
    read_main_cpp, read_psd_quick_edit_source, read_source_with_includes, read_viewer_app_main_body,
)

ROOT = Path(__file__).resolve().parents[1]
SOURCE_SUFFIXES = {'.h', '.hpp', '.cpp', '.cc', '.cxx', '.c', '.inc'}
failures = {i: [] for i in range(1, 20)}
contract_cache = {}


def read(rel: str, encoding: str = 'utf-8-sig') -> str:
    return (ROOT / rel).read_text(encoding=encoding, errors='replace')


def need(item: int, condition: bool, message: str) -> None:
    if not condition:
        failures[item].append(message)


def production_text() -> str:
    chunks = []
    for base in (ROOT / 'src', ROOT / 'external'):
        for path in sorted(base.rglob('*')):
            if path.suffix.lower() not in SOURCE_SUFFIXES:
                continue
            parts = {part.lower() for part in path.parts}
            if 'tests' in parts or 'demo' in parts:
                continue
            chunks.append(path.read_text(encoding='utf-8-sig', errors='replace'))
    return '\n'.join(chunks)


def run_contract(rel: str):
    if rel not in contract_cache:
        proc = subprocess.run(
            [sys.executable, rel], cwd=ROOT, text=True,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
        contract_cache[rel] = (proc.returncode == 0, proc.stdout.strip())
    return contract_cache[rel]


def require_contract(item: int, rel: str) -> None:
    ok, output = run_contract(rel)
    need(item, ok, f'{rel} failed: {output[-2000:]}')


MAIN = read_viewer_app_main_body(ROOT)
CMAKE = read('CMakeLists.txt')
SURFACE = read('src/image_surface.h')
RENDITION = read('src/image_rendition.h')
BUDGET = read('src/resource_budget.h')
SESSION = read('src/edit_session.h')
DOCUMENT = read('src/qiewer_document.h')
REGION = read('src/region_request.h')
ADAPTER = read('src/decoded_image_surface_adapter.h')
PDF = read('src/pdf_document.cpp')
PROCESS_CONTRACT = read('src/ipc/process_contract.h')
AI_PDFIUM = read('external/AiElementEdit/src/ai_pdfium_runtime.cpp')
PSD_ADAPTER = read('external/PsdQuickEdit/src/psd_document_adapter.cpp')
PSD_UI = read_psd_quick_edit_source(ROOT)
AI_UI = read_source_with_includes('external/AiElementEdit/src/ai_element_edit_window.cpp', ROOT)
AI_DOC_H = read('external/AiElementEdit/src/ai_element_document.h')
AI_WORKER_H = read('external/AiElementEdit/src/ai_element_worker.h')
MODEL_PROTOCOL = read('src/ipc/model_worker_protocol.h')
MODEL_CLIENT = read('src/ipc/model_worker_client_win.h')
MODEL_WORKER = read('external/QiewerAdvancedPreview/tools/model_worker.cpp')
ALL_PRODUCTION = production_text()

# 1. ViewerApp is the single application composition root.
need(1, len(re.findall(r'\bclass\s+ViewerApp\b', read_main_cpp(ROOT))) == 1,
     'src/main.cpp must contain exactly one ViewerApp class definition')
for token in (r'\bclass\s+ViewerController\b', r'\bclass\s+ApplicationController\b'):
    need(1, re.search(token, ALL_PRODUCTION) is None,
         f'forbidden second application controller definition: {token}')

# 2. Runtime/Session writable ownership is unique and remains encapsulated.
require_contract(2, 'tools/test_architecture_ownership_contract.py')
require_contract(2, 'tools/test_common_async_authority_contract.py')

# 3. No process-wide Global Decode Scheduler; load/prefetch ownership remains in current runtimes.
need(3, 'GlobalDecodeScheduler' not in ALL_PRODUCTION,
     'GlobalDecodeScheduler authority exists in production source')
require_contract(3, 'tools/test_image_load_ownership_contract.py')
require_contract(3, 'tools/test_modularization_v3_phase7_prefetch_scheduler_contract.py')

# 4. No second Global CacheManager; ImageCacheRuntime remains the cache/prefetch owner.
need(4, 'GlobalCacheManager' not in ALL_PRODUCTION,
     'GlobalCacheManager authority exists in production source')
require_contract(4, 'tools/test_image_cache_ownership_contract.py')

# 5. ImageSurface / ImageRendition / SurfaceView have one canonical definition.
need(5, len(re.findall(r'\bclass\s+ImageSurface\s+final\b', ALL_PRODUCTION)) == 1,
     'ImageSurface must have exactly one production definition')
need(5, len(re.findall(r'\bstruct\s+ImageRendition\s*\{', ALL_PRODUCTION)) == 1,
     'ImageRendition must have exactly one production definition')
need(5, len(re.findall(r'\bclass\s+SurfaceView\s+final\b', ALL_PRODUCTION)) == 1,
     'SurfaceView must have exactly one production definition')

# 6. Generation is a tag carried by requests/results; mutable authority stays with runtime/session owners.
need(6, len(re.findall(r'\bclass\s+GenerationTag\s+final\b', ALL_PRODUCTION)) == 1,
     'GenerationTag must have exactly one production definition')
need(6, 'GenerationTag generation{};' in RENDITION,
     'ImageRendition no longer carries GenerationTag')
need(6, 'header.generation = fasticc::GenerationTag(generation);' in MODEL_CLIENT and
     'fasticc::GenerationTag generation{};' in PROCESS_CONTRACT,
     'shared IPC envelope no longer transports the caller generation tag')
require_contract(6, 'tools/test_common_async_authority_contract.py')

# 7. ResourceBudgetCoordinator coordinates pressure only; it is not a business cache/document owner.
for token in ('DecodedImage', 'ID2D1Bitmap', 'QiewerDocument', 'PdfDocumentSession'):
    need(7, token not in BUDGET, f'ResourceBudgetCoordinator owns business type {token}')
need(7, 'reclaim' in BUDGET and 'softQuotaBytes' in BUDGET and
     'never' in BUDGET and 'deletes business objects' in BUDGET and
     "changes an owner's eviction policy" in BUDGET,
     'resource budget no longer documents callback-only reclaim semantics')

# 8-9. Persistent document and writable session are separate; EditSession is alias-only.
require_contract(8, 'tools/test_pr07_qiewer_document_contract.py')
require_contract(8, 'tools/test_pr08_document_core_contract.py')
need(8, 'Persistent document content only' in DOCUMENT,
     'QiewerDocument persistent-content boundary comment missing')
require_contract(9, 'tools/test_pr07_qiewer_document_contract.py')
need(9, SESSION.count('using EditSession = DocumentSession;') == 1 and 'class EditSession' not in SESSION,
     'EditSession returned as a second writable session authority')

# 10. PSD UI talks to the current PSD backend/adapter, not a future third-party document API directly.
require_contract(10, 'external/PsdQuickEdit/tests/test_static_contract.py')
need(10, 'ToQiewerDocument' in PSD_ADAPTER and 'psd-current://' in PSD_ADAPTER,
     'PSD backend -> QiewerDocument adapter boundary missing')
for token in ('PhotoshopAPI', 'OpenImageIO', 'OIIO::', 'OpenImageIO::'):
    need(10, token not in PSD_UI, f'PSD UI directly references forbidden third-party backend: {token}')

# 11. AI keeps its current document/worker authority. PR09 QiewerDocument is a read-only
# neutral shadow only and must not become UI/worker production render authority.
require_contract(11, 'external/AiElementEdit/tests/test_static_contract.py')
require_contract(11, 'external/AiElementEdit/tests/test_pr09_neutral_contract.py')
for token in ('class VectorDocument', 'struct VectorDocument', 'DocumentSession'):
    need(11, token not in AI_UI + AI_DOC_H + AI_WORKER_H,
         f'AI path introduces a second writable/document authority: {token}')
need(11, 'class AiElementDocument' in AI_DOC_H and 'class AiElementWorker' in AI_WORKER_H,
     'AI document/worker service boundary missing')
need(11, 'NeutralQiewerDocuments()' in AI_DOC_H and
     'NeutralQiewerDocuments()' not in AI_UI and 'NeutralQiewerDocuments()' not in AI_WORKER_H,
     'AI neutral QiewerDocument shadow escaped into UI/worker authority')

# 12. PDF worker is a rendering/process service; current page/zoom/fit/generation stay in PdfSessionRuntime.
require_contract(12, 'tools/test_pr13_pdf_worker_contract.py')

# 13. 3D worker accepts request state but does not become Viewer mode/path/presentation authority.
require_contract(13, 'external/QiewerAdvancedPreview/tests/test_preview_contract.py')
for token in ('ViewerApp', 'AdvancedPreviewHost', 'currentMode_', 'presentation_'):
    need(13, token not in MODEL_WORKER + MODEL_CLIENT,
         f'3D worker/client owns host presentation authority: {token}')
need(13, 'LoadModel' in MODEL_PROTOCOL and 'SurfaceReady' in MODEL_PROTOCOL,
     '3D worker request/result protocol boundary missing')

# 14. Future heavy backends/SDKs are not silently hard dependencies of the normal build.
for pattern in (
    r'find_package\s*\(\s*(?:OpenImageIO|OIIO)\b',
    r'find_package\s*\(\s*PhotoshopAPI\b',
    r'find_package\s*\(\s*Clipper2\b',
    r'find_package\s*\(\s*CUDAToolkit\b',
    r'enable_language\s*\(\s*CUDA\b',
    r'find_package\s*\(\s*Vulkan\b',
):
    need(14, re.search(pattern, CMAKE, re.IGNORECASE) is None,
         f'ungated hard dependency in root CMake: {pattern}')
need(14, 'Normal configure/build is intentionally offline' in CMAKE,
     'normal-build offline dependency contract missing')
require_contract(14, 'tools/test_restore_dependency_gate.py')

# 15. Ordinary JPG/PNG stay on the direct raster path, not Document/OIIO/IPC.
raster_files = '\n'.join(read(rel) for rel in (
    'src/image_decode.cpp', 'src/image_format_policy.cpp',
    'src/jpeg_fast_decoder.cpp', 'src/jpeg_fast_decoder.h',
    'src/png_structure.cpp', 'src/png_quantizer.cpp', 'src/png_perceptual.cpp'))
for token in ('QiewerDocument', 'OpenImageIO', 'PhotoshopAPI', 'model_worker', 'pdf_worker'):
    need(15, token not in raster_files, f'ordinary JPG/PNG raster path depends on {token}')
format_catalogue = read('external/QiewerAdvancedPreview/preview/include/qiewer_preview/format_catalogue.h')
need(15, 'DecodeJpegFast' in raster_files and 'FormatFeature::JpegFamily' in raster_files and
     'FormatFeature::Editable' in raster_files and 'L".jpg"' in format_catalogue and 'L".png"' in format_catalogue,
     'direct JPG/PNG raster routing evidence missing')

# 16. One Color Contract: source -> working sRGB -> optional display-prepared monitor bytes.
for token in ('Source,', 'Working,', 'DisplayPrepared'):
    need(16, token in SURFACE, f'ColorState missing {token}')
need(16, 'workingColor.state = ColorState::Working;' in ADAPTER and
     'displayColor.state = ColorState::DisplayPrepared;' in ADAPTER,
     'legacy adapter does not label working/display-prepared bytes explicitly')
need(16, 'const std::vector<BYTE>& srgbPixels' in MAIN and
     'HRESULT ConvertSrgbPixelsForMonitor(' in MAIN,
     'monitor transform no longer takes working sRGB bytes explicitly')
for bad in ('displayPixels, monitorProfilePath', 'animationDisplayFrames[index],'):
    need(16, bad not in MAIN, f'possible duplicate monitor transform input: {bad}')
psd_entry = re.search(r'void PreparePsdEditorEntryPreview\([^)]*\)[^{]*\{(?P<body>.*?)\n    \}', MAIN, re.S)
need(16, psd_entry is not None and
     'currentImage_->srgbPixels' in psd_entry.group('body') and
     'displayPixels' not in psd_entry.group('body'),
     'PSD editor entry preview must pass working srgbPixels instead of monitor-prepared displayPixels')

# 17. Ordinary PDF stays on Windows.Data.Pdf; AI object editing owns its separate PDFium runtime.
need(17, 'winrt/Windows.Data.Pdf.h' in PDF and 'Windows::Data::Pdf' in PDF,
     'ordinary PDF path no longer uses Windows.Data.Pdf')
need(17, 'FPDF_' not in PDF and 'pdfium' not in PDF.lower(),
     'ordinary PDF implementation is coupled to PDFium')
need(17, 'FPDF_' in AI_PDFIUM and 'pdfium.dll' in AI_PDFIUM and 'Windows.Data.Pdf' not in AI_PDFIUM,
     'AI PDFium runtime is not isolated from ordinary PDF')

# 18. Compare auto-version authority remains retired; per-pane suffix labels are allowed.
require_contract(18, 'tools/test_compare_version_strip_contract.py')

# 19. LargeRaster only advertises true region/native-pyramid capability.
need(19, 'if (capabilities.region) append(LargeRasterStage::VisibleRegion);' in REGION,
     'VisibleRegion is not capability-gated')
legacy = re.search(r'LegacyFullFrameCapabilities\([^)]*\)[^{]*\{(?P<body>.*?)\n\}', REGION, re.S)
need(19, legacy is not None and 'return {true, previewAvailable, true, false, false};' in legacy.group('body'),
     'legacy full-frame adapters falsely advertise region/native-pyramid decode')
need(19, 'bounded previews' in REGION and 'not equivalent to true source-region decode' in REGION,
     'region-capability honesty rationale missing')

passed = 0
for item in range(1, 20):
    if failures[item]:
        print(f'{item:02d} FAIL')
        for message in failures[item]:
            print(f'   - {message}')
    else:
        passed += 1
        print(f'{item:02d} PASS')

if passed != 19:
    print(f'FINAL ARCHITECTURE ACCEPTANCE: FAIL {passed}/19')
    sys.exit(1)
print('FINAL ARCHITECTURE ACCEPTANCE: PASS 19/19')
