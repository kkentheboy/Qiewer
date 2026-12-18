#!/usr/bin/env python3
from pathlib import Path

from viewer_app_source import read_viewer_app_main_body
ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)

needle = 'if (ocrOverlay_.UsesSplitWorkspace() && !ocrOverlay_.IsDocumentMode()) {'
assert needle in MAIN
if 'void HandlePdfKeyRoute(WPARAM key, bool control)' in MAIN:
    pdf_key = MAIN[MAIN.index('void HandlePdfKeyRoute(WPARAM key, bool control)'):MAIN.index('void HandleAdvancedPreview3DKeyRoute(')]
    assert needle in pdf_key
    assert 'EscapeActionTarget::OcrWorkspace' in MAIN and 'CloseOcrWorkspace();' in MAIN
    for token in ('VK_LEFT','VK_RIGHT','VK_PRIOR','VK_NEXT','VK_HOME','VK_END'):
        assert pdf_key.index(needle) < pdf_key.index(token)
else:
    handle = MAIN[MAIN.index('void HandleKey(WPARAM key)'):]
    pdf_key = handle[handle.index('if (pdfRuntime_.DocumentActive()) {'):handle.index('if (advancedPreviewHost_.AdvancedActive())')]
    assert needle in pdf_key
    assert 'if (key == VK_ESCAPE) { CloseOcrWorkspace(); return; }' in pdf_key
    for token in ('VK_LEFT','VK_RIGHT','VK_PRIOR','VK_NEXT','VK_HOME','VK_END'):
        assert pdf_key.index(needle) < pdf_key.index(token)

if 'transientPdfOcrSplit = ocrOverlay_.UsesSplitWorkspace() && !ocrOverlay_.IsDocumentMode();' in MAIN:
    assert 'transientPdfOcrSplit = ocrOverlay_.UsesSplitWorkspace() && !ocrOverlay_.IsDocumentMode();' in MAIN
    if 'SetControlEnabledIfChanged(pdfPreviousButton_, !transientPdfOcrSplit' in MAIN:
        assert 'SetControlEnabledIfChanged(pdfPreviousButton_, !transientPdfOcrSplit' in MAIN
        assert 'SetControlEnabledIfChanged(pdfNextButton_, !transientPdfOcrSplit' in MAIN
        assert 'SetControlEnabledIfChanged(pdfOcrButton_, !transientPdfOcrSplit' in MAIN
        assert 'SetControlEnabledIfChanged(pdfExportButton_, !transientPdfOcrSplit' in MAIN
    else:
        assert 'const bool transientOcr = ocrOverlay_.UsesSplitWorkspace() && !ocrOverlay_.IsDocumentMode();' in MAIN
        assert 'add(kPdfPreviousPage, !transientOcr' in MAIN
        assert 'add(kPdfNextPage, !transientOcr' in MAIN
        assert 'add(kPdfOcr, !transientOcr' in MAIN
        assert 'add(kPdfExport, !transientOcr' in MAIN
assert '(!ocrOverlay_.UsesSplitWorkspace() || ocrOverlay_.IsDocumentMode())' in MAIN
command = MAIN[MAIN.index('void HandleCommand(UINT id'):MAIN.index('void HandleDroppedImagePath')]
assert 'const bool transientPdfOcrSplit = pdfRuntime_.DocumentActive()' in command
for token in ('kPdfSearch','kPdfOcr','kPdfOcrCurrentPage','kPdfOcrSelectionBox','kPdfExport','kPdfSendPhotoshop'):
    assert token in command[command.index('blockedPdfWorkspaceCommand'):command.index('if (blockedPdfWorkspaceCommand) return;')]
assert 'if (ocrOverlay_.IsDocumentMode()) {' in MAIN and 'ocrOverlay_.FocusDocumentPage(pdfRuntime_.PageIndex(), false);' in MAIN
print('PASS: transient PDF OCR split is modal; document mode still follows pages')
