from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
REPO_ROOT = ROOT.parents[1]
sys.path.insert(0, str(REPO_ROOT / 'tools'))
from viewer_app_source import read_source_with_includes

errors = []

def read(rel):
    return (ROOT / rel).read_text(encoding='utf-8', errors='replace')

def check(cond, msg):
    if not cond:
        errors.append(msg)

cmake = read('CMakeLists.txt')
root_cmake = (REPO_ROOT / 'CMakeLists.txt').read_text(encoding='utf-8', errors='replace')
contract_suite = (REPO_ROOT / 'tools' / 'run_contract_suite.py').read_text(encoding='utf-8', errors='replace')
doc_h = read('src/ai_element_document.h')
scene_h = read('src/ai_retained_scene.h')
scene = read('src/ai_retained_scene.cpp')
renderer = read('src/ai_retained_renderer.cpp')
worker = read('src/ai_element_worker.cpp')
ui = read_source_with_includes('src/ai_element_edit_window.cpp', ROOT)

check('class AiRetainedScene final' in scene_h and 'BuildBvh' in scene_h and 'QueryBvh' in scene_h,
      'retained scene/BVH index missing')
check('AiRetainedScene::Build(neutralDocument_, snapshot_)' in renderer,
      'PR10 retained scene does not consume the verified PR09 neutral document')
check('ViewportPageBounds' in renderer and 'retainedScene_->QueryVisible(pageIndex, viewport)' in renderer,
      'viewport object submission is not driven by the retained spatial index')
check('RenderIsolatedRegion(pageIndex, ids, workspaceBounds' in renderer,
      'retained visible-object set is not submitted to the existing PDFium document')
check('RenderViewportPdfiumLegacy' in renderer and 'Retained submission is an optimization, never a semantic fork' in renderer,
      'retained submission lacks a local semantic fallback to the proven renderer')
check('PageHasAdjustments(pageIndex)' in renderer,
      'software adjustments can bypass the proven compositor')
check('conservativeFallback = !neutralKnown || neutralFallback || !entry.bounds.Valid()' in scene,
      'unsupported or unnormalized objects are not kept conservative')
check('entry.hasChildren && !entry.conservativeFallback' in scene,
      'structural groups can reactivate entire offscreen subtrees')
check('SetVisibilityPdfiumLegacy' in renderer and 'SetAdjustmentPdfiumLegacy' in renderer and
      'TransformElementsPdfiumLegacy' in renderer and 'MarkObjectDirty' in renderer and 'SyncPage' in renderer,
      'edit mutations do not update retained visibility/dirty/spatial state')
check('HitTestPdfiumLegacy' in renderer and 'retainedScene_->HitTest' in renderer,
      'retained hit testing/fallback seam missing')
check('QIEWER_AI_ELEMENT_DOCUMENT_LEGACY_IMPL' in cmake and 'RenderViewportPdfiumLegacy' in doc_h,
      'legacy implementation rename seam missing')
check('src/ai_retained_scene.cpp' in cmake and 'src/ai_retained_renderer.cpp' in cmake and
      'QiewerAiRetainedSceneTests' in cmake and 'test_pr10_retained_contract.py' in contract_suite and
      'QiewerPdfAiContracts' in root_cmake,
      'PR10 sources/tests are not registered')
check('document_->RenderViewport(pageIndex, workspaceBounds' in worker,
      'Worker render authority changed instead of reusing AiElementDocument')
check('std::thread' not in scene_h and 'std::thread' not in scene and 'std::thread' not in renderer,
      'PR10 introduced a second scheduler/thread owner')
check('AiElementWorker' not in scene_h and 'AiElementWorker' not in renderer,
      'retained renderer introduced a second Worker authority')
check('CreateWindow' not in renderer and 'PostMessage' not in renderer and 'WM_' not in renderer,
      'retained renderer leaked into UI/message authority')
check('RequestPreview' in worker and 'CurrentWorkspaceBounds' in ui,
      'existing Worker/UI production path is no longer intact')

if errors:
    print('PR10 retained render contract: FAILED')
    for error in errors:
        print(' -', error)
    sys.exit(1)
print('PR10 retained render contract: PASS')
