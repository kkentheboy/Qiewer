#!/usr/bin/env python3
from pathlib import Path
import re
import sys

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
COMPARE = (ROOT / 'src/compare_session_runtime.h').read_text(encoding='utf-8')
PDF = (ROOT / 'src/pdf_session_runtime.h').read_text(encoding='utf-8')
CMAKE = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8')
SUITE = (ROOT / 'tools/run_contract_suite.py').read_text(encoding='utf-8')

fail=[]
def need(cond,msg):
    if not cond: fail.append(msg)

need('#include "compare_session_runtime.h"' in MAIN, 'main does not include Compare session runtime')
need('#include "pdf_session_runtime.h"' in MAIN, 'main does not include PDF session runtime')
need('fasticc::CompareSessionRuntime compareSession_;' in MAIN, 'ViewerApp does not own one Compare session object')
need('fasticc::PdfSessionRuntime pdfRuntime_;' in MAIN, 'ViewerApp does not own one PDF session object')

legacy_compare = (
    'comparePanePath_', 'comparePaneImage_', 'comparePaneLoadGeneration_', 'comparePaneUpgradeGeneration_',
    'compareLoadThreads_', 'compareLoadPending_', 'compareAsync_', 'compareFamilyNavigationPlan_',
    'compareZoomFactor_', 'compareSyncOperations_', 'compareRoleMru_', 'comparePendingSourceByRole_',
    'comparePendingPathByPane_', 'compareActualSizePending_'
)
legacy_pdf = (
    'pdfDocumentActive_', 'pdfPageIndex_', 'pdfPageCache_', 'pdfAsync_', 'pdfSession_',
    'pdfGeneration_', 'pdfPageBusy_', 'pdfPageSelection_', 'pdfSearchBusy_',
    'pdfOpenCancelToken_', 'pdfPageCancelToken_', 'pdfGalleryCancelToken_',
    'pdfPhotoshopCancelToken_', 'pdfExportCancelToken_', 'pdfTextCancelToken_'
)
for token in legacy_compare + legacy_pdf:
    need(re.search(r'\b'+re.escape(token)+r'\b', MAIN) is None, f'legacy ViewerApp-owned state remains: {token}')

for token in (
    'class CompareSessionRuntime', 'loadGeneration_', 'pendingSourceByRole_', 'paneImage_',
    'loadThreads_', 'loadPending_', 'familyNavigationPlan_', 'zoomFactor_', 'syncOperations_', 'roleMru_'
):
    need(token in COMPARE, f'Compare session is missing owned state: {token}')
for token in (
    'class PdfSessionRuntime', 'documentActive_', 'pageIndex_', 'pageCache_', 'async_', 'session_',
    'generation_', 'pageSelection_', 'searchBusy_', 'openCancel_', 'pageCancel_'
):
    need(token in PDF, f'PDF session is missing owned state: {token}')

# Shared protocol/type definitions must not drift back into main.cpp.
for pattern,label in (
    (r'\bstruct\s+ImageLoadSource\s*\{', 'ImageLoadSource'),
    (r'\bstruct\s+CompareLoadRequest\s*\{', 'CompareLoadRequest'),
    (r'\benum\s+class\s+CompareRole\b', 'CompareRole'),
    (r'\bstruct\s+PdfPageRequestState\s*\{', 'PdfPageRequestState'),
):
    need(re.search(pattern, MAIN) is None, f'{label} definition drifted back into main.cpp')
need('struct ImageLoadSource' in (ROOT/'src/image_load_source.h').read_text(encoding='utf-8'), 'ImageLoadSource is not in shared header')
need('struct CompareLoadRequest' in COMPARE and 'enum class CompareRole' in COMPARE, 'Compare protocol types are not owned by Compare session header')
need('struct PdfPageRequestState' in PDF, 'PDF request state is not owned by PDF session header')

need('QiewerCompareSessionRuntimeTests' in CMAKE, 'Compare session C++ test is not registered')
need('QiewerPdfSessionRuntimeTests' in CMAKE, 'PDF session C++ test is not registered')
need('test_compare_pdf_session_ownership_contract.py' in SUITE and 'QiewerArchitectureContracts' in CMAKE, 'Compare/PDF ownership contract is not registered')

if fail:
    print('COMPARE/PDF SESSION OWNERSHIP CONTRACT FAILED')
    for item in fail: print('-',item)
    sys.exit(1)
print('PASS: Compare/PDF business state is owned by dedicated sessions')
